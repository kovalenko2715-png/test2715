// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

// A render-to-texture camera's Update Mode and Render Shadows (docs/specs/scene-rendering-controls.md
// R16-R21, AC8, AC9, R49): the "camera rtt" passes each frame per mode; When Visible renders on the
// frame its monitor comes into view (its texture then holds the new image) and not while it is out
// of view; Interval renders every updateInterval seconds of scene time; Via Scripting only after
// render(); Render Shadows off draws no shadow and no shadow pass of its own. The When Visible
// bookkeeping over 5,000 meshes is measured ([bench]).

#include "Engine.h"
#include "Scene.h"
#include "component/CameraComponent.h"
#include "component/LightComponent.h"
#include "object/Camera.h"
#include "object/Light.h"
#include "object/Primitive.h"
#include "render/SystemRender.h"
#include "shader/ShaderGlobals.h"
#include "subsystem/RenderSystem.h"
#include "texture/Texture.h"

#include "GpuEnvironment.h"
#include "LogCapture.h"
#include "Readback.h"
#include "support/AllocationCounter.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <memory>
#include <string>
#include <functional>
#include <vector>

namespace RenderTextureCameraGpuTest_cpp {

using namespace jasperengine;
using namespace jasperengine::test;

namespace {

    constexpr int MONITOR_SIZE = 64;

    // the "camera rtt" passes the last frame drew
    int cameraTexturePasses(){
        const PassList list = SystemRender::getPassList(SystemRender::FRAME_STATS_FRAME, false);
        int count = 0;
        for (const PassRecord& pass : list.passes){
            if (pass.executed && std::strcmp(pass.label, "camera rtt") == 0)
                count++;
        }
        return count;
    }

    int passesLabelled(const char* label){
        const PassList list = SystemRender::getPassList(SystemRender::FRAME_STATS_FRAME, false);
        int count = 0;
        for (const PassRecord& pass : list.passes){
            if (pass.executed && std::strcmp(pass.label, label) == 0)
                count++;
        }
        return count;
    }

    struct TargetColours {
        int red = 0;
        int green = 0;
    };

    TargetColours readTarget(Camera& camera){
        TargetColours colours;
        std::vector<uint8_t> rgba;
        Framebuffer* target = camera.getFramebuffer();
        if (!target || !readTexture(target->getRender().getColorTexture(), MONITOR_SIZE, MONITOR_SIZE, rgba))
            return colours;
        for (size_t i = 0; i + 3 < rgba.size(); i += 4){
            if (rgba[i] > 150 && rgba[i + 1] < 80 && rgba[i + 2] < 80) colours.red++;
            if (rgba[i] < 80 && rgba[i + 1] > 150 && rgba[i + 2] < 80) colours.green++;
        }
        return colours;
    }

    // The display camera looks down -Z at a monitor (a quad showing the texture camera's image) at
    // the origin; the texture camera, far to the side, looks at a red box nothing else sees.
    class RenderTextureCameraGpu : public ::testing::Test {
    protected:
        Scene scene;
        Camera camera{&scene};
        Camera monitorCamera{&scene};
        Primitive subject{&scene};
        Primitive monitor{&scene};

        void SetUp() override{
            GpuEnvironment::setView(320, 180, 320, 180, Scaling::STRETCH);
            scene.setBackgroundColor(0.0f, 0.0f, 0.0f, 1.0f);
            camera.setType(CameraType::CAMERA_PERSPECTIVE);
            camera.setPosition(0.0f, 0.0f, 10.0f);
            camera.setTarget(0.0f, 0.0f, 0.0f);
            camera.setFarClip(100.0f);
            camera.activate();

            subject.createBox(2.0f, 2.0f, 2.0f);
            subject.setPosition(200.0f, 0.0f, 0.0f);
            subject.setColor(1.0f, 0.0f, 0.0f);
            subject.setReceiveLights(false);

            monitorCamera.setType(CameraType::CAMERA_PERSPECTIVE);
            monitorCamera.setPosition(200.0f, 0.0f, 6.0f);
            monitorCamera.setTarget(200.0f, 0.0f, 0.0f);
            monitorCamera.setRenderToTexture(true);
            monitorCamera.setFramebufferSize(MONITOR_SIZE, MONITOR_SIZE);

            monitor.createPlane(4.0f, 4.0f);
            monitor.setRotation(90.0f, 0.0f, 0.0f);
            monitor.setPosition(0.0f, 0.0f, 0.0f);
            monitor.setTexture(monitorCamera.getFramebuffer());
            monitor.setReceiveLights(false);
            Engine::setScene(&scene);
        }

        void TearDown() override{
            Engine::removeScene(&scene);
            Engine::setFixedDeltatime(0.0);
            GpuEnvironment::resetView();
        }

        RenderSystem& render(){ return *scene.getSystem<RenderSystem>(); }

        void loaded(){
            Scene* current = &scene;
            ASSERT_TRUE(GpuEnvironment::runFrames([current](){ return current->getSystem<RenderSystem>()->isAllLoaded(); }));
        }

        // the "camera rtt" passes of each of the next frames
        std::vector<int> passesOverFrames(int frames){
            std::vector<int> passes;
            for (int i = 0; i < frames; i++){
                GpuEnvironment::drawFrames(1);
                passes.push_back(cameraTexturePasses());
            }
            return passes;
        }

        const RenderSystem::RenderTextureCameraStats* stats(){
            for (const RenderSystem::RenderTextureCameraStats& row : render().getRenderTextureCameraStats()){
                if (row.entity == monitorCamera.getEntity())
                    return &row;
            }
            return nullptr;
        }

        std::string skipReason(){
            const RenderSystem::RenderTextureCameraStats* row = stats();
            return row && row->skipReason ? row->skipReason : "";
        }
    };

}

TEST_F(RenderTextureCameraGpu, EveryFrameRendersEachFrameAndDisabledNone){
    JASPER_REQUIRE_GPU();
    loaded();
    EXPECT_EQ(scene.getComponent<CameraComponent>(monitorCamera.getEntity()).updateMode, CameraUpdateMode::EVERY_FRAME) << "the default";
    EXPECT_EQ(passesOverFrames(3), std::vector<int>({1, 1, 1}));
    ASSERT_NE(stats(), nullptr);
    EXPECT_TRUE(stats()->rendered);
    EXPECT_EQ(stats()->framesWithoutConsumer, 0u) << "the monitor is drawn each frame";
    EXPECT_GT(readTarget(monitorCamera).red, 200) << "its image is the red box";

    // the monitor out of view: still every frame, and the frames without a consumer count up
    monitor.setPosition(0.0f, 0.0f, 40.0f);
    EXPECT_EQ(passesOverFrames(5), std::vector<int>({1, 1, 1, 1, 1}));
    EXPECT_GE(stats()->framesWithoutConsumer, 4u);

    monitorCamera.setEnabled(false);
    EXPECT_EQ(passesOverFrames(2), std::vector<int>({0, 0}));
    EXPECT_EQ(skipReason(), "disabled");
    EXPECT_GT(readTarget(monitorCamera).red, 200) << "a disabled camera keeps its last image";
    EXPECT_NO_ENGINE_ERRORS();
}

TEST_F(RenderTextureCameraGpu, WhenVisibleRendersOnTheFrameItsMonitorComesIntoView){
    JASPER_REQUIRE_GPU();
    monitorCamera.setUpdateMode(CameraUpdateMode::WHEN_VISIBLE);
    loaded();
    EXPECT_EQ(passesOverFrames(3), std::vector<int>({1, 1, 1})) << "its monitor is in view";
    EXPECT_GT(readTarget(monitorCamera).red, 200);

    // out of view: the frame after the last one that drew the monitor, nothing
    monitor.setPosition(0.0f, 0.0f, 40.0f);
    const std::vector<int> outside = passesOverFrames(6);
    EXPECT_EQ(outside[0], 1) << "the monitor was drawn the frame before";
    EXPECT_EQ(std::vector<int>(outside.begin() + 1, outside.end()), std::vector<int>({0, 0, 0, 0, 0}));
    EXPECT_EQ(skipReason(), "no_consumer");
    EXPECT_FALSE(stats()->rendered);

    // the scene it films changes while nobody looks: its texture keeps the old image
    subject.setColor(0.0f, 1.0f, 0.0f);
    EXPECT_EQ(passesOverFrames(2), std::vector<int>({0, 0}));
    EXPECT_GT(readTarget(monitorCamera).red, 200) << "skipped frames keep the last image";
    EXPECT_EQ(readTarget(monitorCamera).green, 0);

    // back in view: rendered on that very frame, before the display camera draws the monitor
    monitor.setPosition(0.0f, 0.0f, 0.0f);
    GpuEnvironment::drawFrames(1);
    EXPECT_EQ(cameraTexturePasses(), 1) << "rendered on the frame the monitor came into view";
    EXPECT_TRUE(stats()->rendered);
    const TargetColours entered = readTarget(monitorCamera);
    EXPECT_GT(entered.green, 200) << "the new image on that frame";
    EXPECT_EQ(entered.red, 0);
    EXPECT_EQ(passesOverFrames(2), std::vector<int>({1, 1}));
    EXPECT_NO_ENGINE_ERRORS();
}

// A camera texture bound as a shader global may be read by any draw: When Visible renders it each frame
TEST_F(RenderTextureCameraGpu, WhenVisibleAsAShaderGlobalRendersEachFrame){
    JASPER_REQUIRE_GPU();
    monitorCamera.setUpdateMode(CameraUpdateMode::WHEN_VISIBLE);
    monitor.setPosition(0.0f, 0.0f, 40.0f);
    loaded();
    EXPECT_EQ(passesOverFrames(3), std::vector<int>({0, 0, 0})) << "nothing shows it";
    const int id = ShaderGlobals::propertyToID("_RenderTextureCameraGpuMonitor");
    Texture texture;
    texture.setFramebuffer(monitorCamera.getFramebuffer());
    ASSERT_TRUE(ShaderGlobals::setTexture(id, texture));
    EXPECT_EQ(passesOverFrames(3), std::vector<int>({1, 1, 1}));
    ShaderGlobals::clearTexture(id);
    EXPECT_EQ(passesOverFrames(2), std::vector<int>({0, 0}));
    EXPECT_NO_ENGINE_ERRORS();
}

namespace {

    // the frames of 20 at which an Interval camera of 0.5 s rendered, its clock 0.1 s a frame
    std::vector<int> renderTextureIntervalFrames(RenderSystem& render, const std::function<std::vector<int>(int)>& passesOverFrames){
        render.setRenderTextureClock([t = 0.0]() mutable { return t += 0.1; });
        // (21 frames: the clock's first reading only starts it, 20 steps of 0.1 s follow)
        const std::vector<int> passes = passesOverFrames(21);
        std::vector<int> rendered;
        for (int i = 0; i < (int)passes.size(); i++){
            EXPECT_LE(passes[i], 1);
            if (passes[i] == 1)
                rendered.push_back(i);
        }
        return rendered;
    }

}

// R18: unscaled time (the Interval clock is not the scene's dt), so the beat holds at edit time and
// behind a pause menu at time scale 0
TEST_F(RenderTextureCameraGpu, IntervalRendersEveryUpdateIntervalOfUnscaledTime){
    JASPER_REQUIRE_GPU();
    loaded();
    monitorCamera.setUpdateMode(CameraUpdateMode::INTERVAL);
    monitorCamera.setUpdateInterval(0.5f);
    GpuEnvironment::drawFrames(1);
    auto frames = [this](int n){ return passesOverFrames(n); };
    std::vector<int> rendered = renderTextureIntervalFrames(render(), frames);
    ASSERT_EQ(rendered.size(), 4u) << "2 s at 0.5 s";
    for (size_t i = 1; i < rendered.size(); i++)
        EXPECT_EQ(rendered[i] - rendered[i - 1], 5) << "a render every 5 frames of 0.1 s";
    GpuEnvironment::drawFrames(1);
    if (cameraTexturePasses() == 0){
        EXPECT_EQ(skipReason(), "interval");
    }

    // time scale 0 (a pause menu): the game's clock stands still, the monitor's beat does not
    Engine::setTimeScale(0.0f);
    rendered = renderTextureIntervalFrames(render(), frames);
    Engine::setTimeScale(1.0f);
    EXPECT_EQ(rendered.size(), 4u) << "at time scale 0 the Interval camera keeps rendering";
    render().setRenderTextureClock(nullptr);
    EXPECT_NO_ENGINE_ERRORS();
}

// R19: a Via Scripting camera renders once before its first render(), then waits for it
TEST_F(RenderTextureCameraGpu, ViaScriptingRendersOnceBeforeItsFirstRender){
    JASPER_REQUIRE_GPU();
    monitorCamera.setUpdateMode(CameraUpdateMode::VIA_SCRIPTING);
    // from its very first frame: one render (its target holds an image), then none
    const std::vector<int> first = passesOverFrames(6);
    int renders = 0;
    for (int passes : first)
        renders += passes;
    EXPECT_EQ(renders, 1) << "one render before the first render()";
    EXPECT_EQ(first.front(), 1) << "on its first frame";
    loaded();
    EXPECT_EQ(passesOverFrames(3), std::vector<int>({0, 0, 0}));
    EXPECT_EQ(skipReason(), "not_requested");
    EXPECT_NO_ENGINE_ERRORS();
}

// R22: a disabled camera, or one a shader global shows, is no idle camera for the hint
TEST_F(RenderTextureCameraGpu, FramesWithoutConsumerSkipOffAndGlobalCameras){
    JASPER_REQUIRE_GPU();
    loaded();
    monitor.setPosition(0.0f, 0.0f, 40.0f);
    passesOverFrames(3);
    ASSERT_NE(stats(), nullptr);
    EXPECT_GE(stats()->framesWithoutConsumer, 2u) << "nothing shows it: idle frames count";
    monitorCamera.setEnabled(false);
    passesOverFrames(2);
    EXPECT_EQ(stats()->framesWithoutConsumer, 0u) << "a disabled camera renders nothing: no idle frames";
    monitorCamera.setEnabled(true);
    const int id = ShaderGlobals::propertyToID("_RenderTextureCameraGpuIdle");
    Texture texture;
    texture.setFramebuffer(monitorCamera.getFramebuffer());
    ASSERT_TRUE(ShaderGlobals::setTexture(id, texture));
    passesOverFrames(2);
    EXPECT_EQ(stats()->framesWithoutConsumer, 0u) << "a shader global may show it on any draw";
    ShaderGlobals::clearTexture(id);
    EXPECT_NO_ENGINE_ERRORS();
}

TEST_F(RenderTextureCameraGpu, ViaScriptingRendersOnlyAfterRender){
    JASPER_REQUIRE_GPU();
    loaded();
    monitorCamera.setUpdateMode(CameraUpdateMode::VIA_SCRIPTING);
    EXPECT_EQ(passesOverFrames(3), std::vector<int>({0, 0, 0}));
    EXPECT_EQ(skipReason(), "not_requested");

    subject.setColor(0.0f, 1.0f, 0.0f);
    monitorCamera.render();
    monitorCamera.render();
    EXPECT_EQ(passesOverFrames(3), std::vector<int>({1, 0, 0})) << "two calls in a frame: one render, the next frame";
    EXPECT_GT(readTarget(monitorCamera).green, 200);

    // render() on a camera of another mode forces a render too (an Interval one between its beats)
    Engine::setFixedDeltatime(0.1);
    monitorCamera.setUpdateMode(CameraUpdateMode::INTERVAL);
    monitorCamera.setUpdateInterval(100.0f);
    GpuEnvironment::drawFrames(2);
    EXPECT_EQ(cameraTexturePasses(), 0);
    monitorCamera.render();
    EXPECT_EQ(passesOverFrames(2), std::vector<int>({1, 0}));
    EXPECT_NO_ENGINE_ERRORS();
}

namespace {

    // pixels of the target much darker than its brightest: the floor in shadow
    int renderTextureShadowedPixels(Camera& camera){
        std::vector<uint8_t> rgba;
        Framebuffer* target = camera.getFramebuffer();
        if (!target || !readTexture(target->getRender().getColorTexture(), MONITOR_SIZE, MONITOR_SIZE, rgba))
            return -1;
        int brightest = 0;
        for (size_t i = 0; i + 3 < rgba.size(); i += 4)
            brightest = std::max(brightest, (int)rgba[i]);
        int dark = 0;
        for (size_t i = 0; i + 3 < rgba.size(); i += 4){
            if ((int)rgba[i] * 2 < brightest)
                dark++;
        }
        return dark;
    }

}

// the texture camera looks straight down at a lit floor, the box floating over it and a sun casting
// its shadow beside it; the display camera sees none of it
TEST_F(RenderTextureCameraGpu, RenderShadowsOffDrawsNoShadow){
    JASPER_REQUIRE_GPU();
    Light sun(&scene);
    Primitive floor(&scene);
    monitor.setPosition(0.0f, 0.0f, 40.0f);
    subject.setReceiveLights(true);
    subject.setColor(1.0f, 1.0f, 1.0f);
    subject.setPosition(200.0f, 2.0f, 0.0f);
    floor.createPlane(30.0f, 30.0f);
    floor.setPosition(200.0f, 0.0f, 0.0f);
    floor.setColor(1.0f, 1.0f, 1.0f);
    monitorCamera.setType(CameraType::CAMERA_ORTHO);
    monitorCamera.setOrtho(-6.0f, 6.0f, -6.0f, 6.0f, 1.0f, 60.0f);
    monitorCamera.setPosition(200.0f, 20.0f, 0.0f);
    monitorCamera.setUp(0.0f, 0.0f, -1.0f);
    monitorCamera.setTarget(200.0f, 0.0f, 0.0f);
    sun.setType(LightType::DIRECTIONAL);
    sun.setDirection(0.6f, -1.0f, 0.0f);
    sun.setIntensity(3.0f);
    sun.setShadows(true);
    sun.setShadowUpdateMode(ShadowUpdateMode::EVERY_FRAME);
    loaded();
    GpuEnvironment::drawFrames(2);
    const int shadowedOn = renderTextureShadowedPixels(monitorCamera);
    const int shadowPassesOn = passesLabelled("shadow");
    std::printf("[gpu] Render Shadows on: %d shadowed pixels of %d, %d shadow passes\n", shadowedOn, MONITOR_SIZE * MONITOR_SIZE,
                shadowPassesOn);
    EXPECT_GT(shadowedOn, 40) << "the box's shadow on the floor";
    EXPECT_GE(shadowPassesOn, 1);

    monitorCamera.setRenderShadows(false);
    GpuEnvironment::drawFrames(3);
    const int shadowedOff = renderTextureShadowedPixels(monitorCamera);
    const int shadowPassesOff = passesLabelled("shadow");
    std::printf("[gpu] Render Shadows off: %d shadowed pixels, %d shadow passes\n", shadowedOff, shadowPassesOff);
    EXPECT_EQ(cameraTexturePasses(), 1) << "it still renders";
    EXPECT_LE(shadowedOff, 2) << "no shadow in its image";
    EXPECT_LT(shadowPassesOff, shadowPassesOn) << "its own shadow pass is gone";

    monitorCamera.setRenderShadows(true);
    GpuEnvironment::drawFrames(3);
    EXPECT_GT(renderTextureShadowedPixels(monitorCamera), 40) << "on again: the shadow is back";
    EXPECT_NO_ENGINE_ERRORS();
}

// R49: the When Visible bookkeeping of 4 cameras none of whose monitors is in view, over 5,000
// meshes (the frustum pre-test walks them all each frame)
TEST_F(RenderTextureCameraGpu, WhenVisibleBookkeepingBench){
    JASPER_REQUIRE_GPU();
    monitorCamera.setUpdateMode(CameraUpdateMode::WHEN_VISIBLE);
    monitor.setPosition(0.0f, 0.0f, 40.0f);
    std::vector<std::unique_ptr<Camera>> cameras;
    std::vector<std::unique_ptr<Primitive>> monitors;
    for (int c = 0; c < 3; c++){
        cameras.push_back(std::make_unique<Camera>(&scene));
        Camera& extra = *cameras.back();
        extra.setType(CameraType::CAMERA_PERSPECTIVE);
        extra.setPosition(200.0f, 0.0f, 6.0f + (float)c);
        extra.setTarget(200.0f, 0.0f, 0.0f);
        extra.setRenderToTexture(true);
        extra.setFramebufferSize(MONITOR_SIZE, MONITOR_SIZE);
        extra.setUpdateMode(CameraUpdateMode::WHEN_VISIBLE);
        monitors.push_back(std::make_unique<Primitive>(&scene));
        monitors.back()->createPlane(1.0f, 1.0f);
        monitors.back()->setPosition(3.0f * (float)c, 0.0f, 50.0f);
        monitors.back()->setTexture(extra.getFramebuffer());
    }
    // behind the display camera: walked by the pre-test, culled by the passes
    std::vector<std::unique_ptr<Primitive>> meshes;
    for (int i = 0; i < 5000; i++){
        meshes.push_back(std::make_unique<Primitive>(&scene));
        meshes.back()->createBox(0.2f, 0.2f, 0.2f);
        meshes.back()->setPosition((float)(i % 100) - 50.0f, (float)(i / 100) - 25.0f, 60.0f);
    }
    loaded();
    GpuEnvironment::drawFrames(2);

    constexpr int FRAMES = 60;
    double total = 0.0;
    double worst = 0.0;
    for (int i = 0; i < FRAMES; i++){
        GpuEnvironment::drawFrames(1);
        EXPECT_EQ(cameraTexturePasses(), 0) << "no monitor is in view";
        const double ms = render().getRenderTextureCameraBookkeepingMs();
        total += ms;
        worst = std::max(worst, ms);
    }
    ASSERT_EQ(render().getRenderTextureCameraStats().size(), 4u);
    const double average = total / FRAMES;
    std::printf("[bench] RenderTextureCameraGpu.WhenVisibleBookkeeping: %.4f ms a frame (worst %.4f) for 4 cameras over 5000 meshes "
                "(budget 0.1 ms)\n", average, worst);
    // a wall-clock budget: enforced where perfSlack() asks for it (the benchmark run)
    if (const double slack = testsupport::perfSlack(); slack > 0.0){
        EXPECT_LE(average, 0.1 * slack);
    }
    EXPECT_NO_ENGINE_ERRORS();
}

}  // namespace RenderTextureCameraGpuTest_cpp
