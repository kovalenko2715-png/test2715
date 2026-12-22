// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// A user report's capture through the engine's frames (docs/specs/shipped-game-diagnostics.md
// R11-R13, AC11): Engine::systemDraw reads the frame Crash.beginReport asked for, but not while
// shaders or pipelines are being made (a stand-in would be in the image): it reads the next one,
// for up to 30 frames, then fails.

#include "Engine.h"
#include "Scene.h"
#include "diag/UserReport.h"
#include "object/Camera.h"
#include "object/Primitive.h"
#include "subsystem/RenderSystem.h"

#include "GpuEnvironment.h"
#include "support/AsyncReceipts.h"

#include "stb_image.h"

#include <gtest/gtest.h>

#include <optional>
#include <string>

namespace CrashUserGpuTest_cpp {

using namespace jasperengine;
using namespace jasperengine::test;

namespace {

    // the test's stand-in for "a pipeline is still being created"
    bool creationHeld = false;

    bool heldProbe() {
        return !creationHeld;
    }

    // The capture itself has a frame limit. Give the encode job time off the render
    // thread, then draw the delivery frame (two updates for a single-threaded encode).
    void drawCapture() {
        ReportEncode encode;
        for (int i = 0; i < diag::userreport::kMaxCaptureFrames && diag::userreport::wantsCapture(); ++i)
            GpuEnvironment::drawFrames(1);
        ASSERT_TRUE(encode.wait());
        GpuEnvironment::drawFrames(encode.queued() ? 1 : 2);
    }

    class CrashUserGpu : public ::testing::Test {
    protected:
        Scene scene;
        Camera camera{&scene};

        void SetUp() override {
            camera.activate();
            scene.setBackgroundColor(1.0f, 0.0f, 0.0f, 1.0f);
            Engine::setScene(&scene);
            diag::userreport::setCreationIdleProbeForTesting(&heldProbe);
            creationHeld = false;
        }

        void TearDown() override {
            diag::userreport::setCreationIdleProbeForTesting(nullptr);
            diag::userreport::reset();
            Engine::removeScene(&scene);
        }
    };

}

TEST_F(CrashUserGpu, CaptureRetriesWhilePipelinesArePending) {
    JASPER_REQUIRE_GPU();
    GpuEnvironment::drawFrames(3);

    bool called = false, ok = false;
    std::string error;
    auto callback = [&](bool shot, const std::string& why) {
        called = true;
        ok = shot;
        error = why;
    };

    // held for 5 frames: no frame is read meanwhile
    creationHeld = true;
    diag::userreport::begin(callback);
    GpuEnvironment::drawFrames(5);
    EXPECT_FALSE(called);
    EXPECT_TRUE(diag::userreport::wantsCapture()) << "still waiting for a frame without stand-ins";

    // then the first frame without one is read and encoded
    creationHeld = false;
    drawCapture();
    ASSERT_TRUE(called) << "the callback never ran";
    EXPECT_TRUE(ok) << error;
    ASSERT_TRUE(diag::userreport::draftHasScreenshot());

    // the draft is the red frame (createReport writes it as screenshot.jpg)
    diag::userreport::Options options;
    options.note = "x";
    std::string createError;
    // no handler in this process: the report stays in memory
    const auto report = diag::userreport::create(options, createError);
    ASSERT_TRUE(report) << createError;
    const std::optional<std::string> jpeg = diag::crash::readReportFile(report->id, "screenshot.jpg");
    ASSERT_TRUE(jpeg);
    int width = 0, height = 0, channels = 0;
    unsigned char* pixels = stbi_load_from_memory(reinterpret_cast<const unsigned char*>(jpeg->data()), static_cast<int>(jpeg->size()),
                                                  &width, &height, &channels, 3);
    ASSERT_NE(pixels, nullptr);
    EXPECT_LE(width, 1280);
    const unsigned char* centre = pixels + (static_cast<size_t>(height / 2) * width + width / 2) * 3;
    EXPECT_GE(centre[0], 255 - 24);
    EXPECT_LE(centre[1], 24);
    EXPECT_LE(centre[2], 24);
    stbi_image_free(pixels);
    diag::crash::markHandled(report->id);

    // creation that never finishes: the capture fails after 30 frames
    called = false;
    creationHeld = true;
    diag::userreport::begin(callback);
    GpuEnvironment::drawFrames(diag::userreport::kMaxCaptureFrames - 1);
    EXPECT_FALSE(called) << "29 frames still wait";
    GpuEnvironment::drawFrames(3);
    ASSERT_TRUE(called);
    EXPECT_FALSE(ok);
    EXPECT_EQ(error, "screenshot_unavailable: shaders still building");
    EXPECT_FALSE(diag::userreport::draftHasScreenshot());
}


namespace {

    // a layer over the fixture's scene with a green unlit plane, drawn as a player draws (no engine
    // target: the window); the engine's own creation check, not the fixture's probe
    struct WindowLayer {
        Scene layer;
        Camera camera{&layer};
        Primitive plane{&layer};
        Framebuffer* target = Engine::getFramebuffer();

        WindowLayer() {
            diag::userreport::setCreationIdleProbeForTesting(nullptr);
            camera.setType(CameraType::CAMERA_PERSPECTIVE);
            camera.setPosition(0.0f, 3.0f, 5.0f);
            camera.setTarget(0.0f, 0.0f, 0.0f);
            camera.activate();
            plane.createPlane(2.0f, 2.0f);
            plane.setColor(0.0f, 1.0f, 0.0f);
            plane.setReceiveLights(false);
            Engine::setFramebuffer(nullptr);
            Engine::addSceneLayer(&layer);
        }
        ~WindowLayer() {
            Engine::setSimulationHeld(false);
            Engine::removeScene(&layer);
            Engine::setFramebuffer(target);
        }
        bool load() {
            Scene* current = &layer;
            return GpuEnvironment::runFrames([current]() { return current->getSystem<RenderSystem>()->isAllLoaded(); });
        }
    };

    // the green pixels of the report's screenshot (the draft made into a report)
    size_t reportGreenPixels() {
        diag::userreport::Options options;
        options.note = "x";
        std::string createError;
        const auto report = diag::userreport::create(options, createError);
        EXPECT_TRUE(report) << createError;
        if (!report) return 0;
        const std::optional<std::string> jpeg = diag::crash::readReportFile(report->id, "screenshot.jpg");
        diag::crash::markHandled(report->id);
        EXPECT_TRUE(jpeg);
        if (!jpeg) return 0;
        int width = 0, height = 0, channels = 0;
        unsigned char* pixels = stbi_load_from_memory(reinterpret_cast<const unsigned char*>(jpeg->data()), static_cast<int>(jpeg->size()),
                                                      &width, &height, &channels, 3);
        EXPECT_NE(pixels, nullptr);
        if (!pixels) return 0;
        size_t green = 0;
        for (int i = 0; i < width * height; i++) {
            const unsigned char* p = pixels + static_cast<size_t>(i) * 3;
            green += (p[1] > 170 && p[0] < 90 && p[2] < 90) ? 1 : 0;
        }
        stbi_image_free(pixels);
        return green;
    }

}

// #1091: a user report asked for while the game draws on the window (a player: no engine target)
// has the objects that loaded for it, a scene layer's among them: its capture frame is not held, so
// its update loads them again for the offscreen target before the draw
TEST_F(CrashUserGpu, AReportFromTheWindowHasTheLayersObjects) {
    JASPER_REQUIRE_GPU();
    WindowLayer window;
    ASSERT_TRUE(window.load());

    bool called = false, ok = false;
    std::string error;
    diag::userreport::begin([&](bool shot, const std::string& why) {
        called = true;
        ok = shot;
        error = why;
    });
    drawCapture();
    ASSERT_TRUE(called) << "the callback never ran";
    ASSERT_TRUE(ok) << error;
    EXPECT_GT(reportGreenPixels(), 500u) << "the layer's plane is in the report";
}

// #1091: a report asked for while the game is held (or the app paused) has no update to load its
// objects for the offscreen target: it waits for the first frame that updated into it, and then
// has them; before, it read the held frame without them
TEST_F(CrashUserGpu, AReportAskedWhileTheGameIsHeldWaitsForItsObjects) {
    JASPER_REQUIRE_GPU();
    WindowLayer window;
    ASSERT_TRUE(window.load());

    bool called = false, ok = false;
    std::string error;
    Engine::setSimulationHeld(true);
    diag::userreport::begin([&](bool shot, const std::string& why) {
        called = true;
        ok = shot;
        error = why;
    });
    GpuEnvironment::drawFrames(5);
    EXPECT_FALSE(called) << "read while held: " << error;
    Engine::setSimulationHeld(false);
    drawCapture();
    ASSERT_TRUE(called) << "the callback never ran";
    ASSERT_TRUE(ok) << error;
    EXPECT_GT(reportGreenPixels(), 500u) << "the layer's plane is in the report";
}

}  // namespace CrashUserGpuTest_cpp
