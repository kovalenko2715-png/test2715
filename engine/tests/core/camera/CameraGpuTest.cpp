// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

// S94 F28 (AC28): a Pixel Perfect Camera sets its camera's span itself (S41 R3), also over an
// Orthographic Size: the bounds a frame draws with are the ones it gives without the Size. And
// without one, the Size's bounds are what a frame draws with (the camera loop applies a Size set
// between canvas changes). glcore and Vulkan.
//
// A scene without a camera of its own draws through its default camera, which draws the UI only
// (Unity's "No cameras rendering"): no mesh or sprite, even where a UI camera's view, the default
// camera's kind, shows them (canvas pixels).

#include "Engine.h"
#include "Scene.h"
#include "component/CameraComponent.h"
#include "object/Camera.h"
#include "object/PixelPerfectCamera.h"
#include "object/Primitive.h"
#include "object/Sprite.h"
#include "object/ui/Image.h"
#include "texture/TextureData.h"
#include "subsystem/RenderSystem.h"

#include "GpuEnvironment.h"
#include "LogCapture.h"
#include "Readback.h"

#include <gtest/gtest.h>

#include <cstdint>
#include <vector>

namespace CameraGpuTest_cpp {

using namespace jasperengine;
using namespace jasperengine::test;

namespace {

    class CameraGpu : public ::testing::Test {
    protected:
        Scene scene;
        Camera camera{&scene};

        void SetUp() override{
            GpuEnvironment::setView(320, 180, 320, 180, Scaling::STRETCH);
            scene.setBackgroundColor(0.0f, 0.0f, 0.0f, 1.0f);
            camera.setType(CameraType::CAMERA_ORTHO);
            camera.setPosition(0.0f, 0.0f, 1.0f);
            camera.activate();
            Engine::setScene(&scene);
        }

        void TearDown() override{
            Engine::removeScene(&scene);
            Engine::setPixelPerfectForcedScale(0);
            GpuEnvironment::resetView();
        }

        CameraComponent& component(){ return scene.getComponent<CameraComponent>(camera.getEntity()); }

        void frames(){
            Scene* current = &scene;
            ASSERT_TRUE(GpuEnvironment::runFrames([current](){ return current->getSystem<RenderSystem>()->isAllLoaded(); }));
            GpuEnvironment::drawFrames(2);
        }
    };

}

TEST_F(CameraGpu, SizeSetBetweenCanvasChangesDraws){
    JASPER_REQUIRE_GPU();
    frames();
    camera.setOrthographicSize(4.0f);
    frames();
    const CameraComponent& c = component();
    EXPECT_FLOAT_EQ(c.topClip, 4.0f);
    EXPECT_FLOAT_EQ(c.bottomClip, -4.0f);
    EXPECT_NEAR(c.rightClip, 4.0f * 320.0f / 180.0f, 1e-4f);
    EXPECT_NO_ENGINE_ERRORS();
}

TEST_F(CameraGpu, PixelPerfectWinsOverOrthographicSize){
    JASPER_REQUIRE_GPU();
    PixelPerfectCamera ppc(&scene, camera.getEntity());
    ppc.setReferenceResolution(Vector2(160.0f, 90.0f));
    frames();
    const CameraComponent& c = component();
    const float left = c.leftClip, right = c.rightClip, bottom = c.bottomClip, top = c.topClip;
    ASSERT_GT(right - left, 10.0f) << "the Pixel Perfect Camera's span is in pixels";

    camera.setOrthographicSize(4.0f);
    scene.getSystem<RenderSystem>()->updateCameraSizeForCanvas(camera.getEntity(), 320.0f, 180.0f);
    frames();
    EXPECT_FLOAT_EQ(c.leftClip, left);
    EXPECT_FLOAT_EQ(c.rightClip, right);
    EXPECT_FLOAT_EQ(c.bottomClip, bottom);
    EXPECT_FLOAT_EQ(c.topClip, top);
    EXPECT_NO_ENGINE_ERRORS();
}

namespace {

    // a 4 x 4 white texture: the sprite's and the image's colour is their own
    TextureData whiteTexture(){
        static const std::vector<uint8_t> pixels(4 * 4 * 4, 255);
        return TextureData(4, 4, 4 * 4 * 4, ColorFormat::RGBA, 4, (void*)pixels.data());
    }

    struct Counts {
        int red = 0;
        int green = 0;
    };

    Counts countColours(){
        Counts counts;
        Framebuffer& target = GpuEnvironment::target();
        std::vector<uint8_t> rgba;
        if (!readTexture(target.getRender().getColorTexture(), (int)target.getWidth(), (int)target.getHeight(), rgba))
            return counts;
        for (size_t i = 0; i + 3 < rgba.size(); i += 4){
            if (rgba[i] > 200 && rgba[i + 1] < 60 && rgba[i + 2] < 60) counts.red++;
            if (rgba[i] < 60 && rgba[i + 1] > 200 && rgba[i + 2] < 60) counts.green++;
        }
        return counts;
    }

    // a scene with no camera: the world at the default UI camera's origin, and a UI Image
    class NoCameraGpu : public ::testing::Test {
    protected:
        Scene scene;

        void SetUp() override{
            GpuEnvironment::setView(320, 180, 320, 180, Scaling::STRETCH);
            scene.setBackgroundColor(0.0f, 0.0f, 0.0f, 1.0f);
        }

        void TearDown() override{
            Engine::removeScene(&scene);
            GpuEnvironment::resetView();
        }

        void frames(){
            Scene* current = &scene;
            ASSERT_TRUE(GpuEnvironment::runFrames([current](){ return current->getSystem<RenderSystem>()->isAllLoaded(); }));
            GpuEnvironment::drawFrames(2);
        }
    };

}

TEST_F(NoCameraGpu, TheDefaultCameraDrawsTheUIAndNoWorld){
    JASPER_REQUIRE_GPU();
    Sprite sprite(&scene);
    sprite.setTexture("nocamera|white", whiteTexture());
    sprite.setSize(64, 64);
    sprite.setColor(1.0f, 0.0f, 0.0f);
    sprite.setPosition(100.0f, 60.0f, 0.0f);
    Primitive box(&scene);
    box.createBox(32.0f, 32.0f, 1.0f);
    box.setColor(1.0f, 0.0f, 0.0f);
    box.setPosition(60.0f, 120.0f, 0.0f);
    Image image(&scene);
    image.setTexture("nocamera|white", whiteTexture());
    image.setSize(40, 40);
    image.setColor(0.0f, 1.0f, 0.0f);
    image.setPosition(240.0f, 20.0f, 0.0f);
    // as a game loads a scene that has no camera
    Engine::setScene(&scene);
    frames();
    const Counts none = countColours();
    EXPECT_EQ(none.red, 0) << "no world through the default camera";
    EXPECT_GT(none.green, 300) << "the UI still draws";

    // a camera of its own of the same kind (a UI camera at the default camera's place): the world
    // again (and the default camera's rule costs it nothing)
    Camera camera(&scene);
    camera.setType(CameraType::CAMERA_UI);
    camera.setPosition(0.0f, 0.0f, 1.0f);
    camera.activate();
    frames();
    const Counts own = countColours();
    EXPECT_GT(own.red, 300) << "the world, through a camera of its own";
    EXPECT_GT(own.green, 300);
    EXPECT_NO_ENGINE_ERRORS();
}

// A disabled camera, or one on an inactive GameObject, renders nothing (Unity): the scene keeps it as
// its camera and the display gets the UI only; enabled again, the world is back on the next frame.
TEST_F(NoCameraGpu, ADisabledOrInactiveCameraDrawsTheUIAndNoWorld){
    JASPER_REQUIRE_GPU();
    Sprite sprite(&scene);
    sprite.setTexture("nocamera|white", whiteTexture());
    sprite.setSize(64, 64);
    sprite.setColor(1.0f, 0.0f, 0.0f);
    sprite.setPosition(100.0f, 60.0f, 0.0f);
    Image image(&scene);
    image.setTexture("nocamera|white", whiteTexture());
    image.setSize(40, 40);
    image.setColor(0.0f, 1.0f, 0.0f);
    image.setPosition(240.0f, 20.0f, 0.0f);
    Camera camera(&scene);
    camera.setType(CameraType::CAMERA_UI);
    camera.setPosition(0.0f, 0.0f, 1.0f);
    camera.activate();
    Engine::setScene(&scene);
    frames();
    EXPECT_GT(countColours().red, 300) << "the world through the camera";
    EXPECT_TRUE(camera.isRendering());

    camera.setEnabled(false);
    frames();
    const Counts disabled = countColours();
    EXPECT_EQ(disabled.red, 0) << "a disabled camera renders no world";
    EXPECT_GT(disabled.green, 300) << "the UI still draws";
    EXPECT_EQ(scene.getCamera(), camera.getEntity()) << "it stays the scene's camera";
    EXPECT_FALSE(camera.isRendering());

    camera.setEnabled(true);
    frames();
    EXPECT_GT(countColours().red, 300) << "enabled again: the world on the next frames";

    camera.setActive(false);
    frames();
    EXPECT_EQ(countColours().red, 0) << "a camera on an inactive GameObject renders no world";
    EXPECT_FALSE(camera.isRendering());
    camera.setActive(true);
    frames();
    EXPECT_GT(countColours().red, 300);

    // rendering to a texture, it draws there and nothing to the display (Unity)
    camera.setRenderToTexture(true);
    frames();
    const Counts toTexture = countColours();
    EXPECT_EQ(toTexture.red, 0) << "a render-to-texture camera draws no world to the display";
    EXPECT_GT(toTexture.green, 300) << "the UI still draws";
    EXPECT_TRUE(camera.isRendering()) << "into its texture";
    camera.setRenderToTexture(false);
    frames();
    EXPECT_GT(countColours().red, 300);
    EXPECT_NO_ENGINE_ERRORS();
}

}  // namespace CameraGpuTest_cpp
