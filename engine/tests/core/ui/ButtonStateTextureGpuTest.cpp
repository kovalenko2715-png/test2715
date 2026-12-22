// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// A Button's Sprite Swap state texture on the headless device. Once a state texture has been drawn
// its CPU pixels are freed (releaseDataAfterLoad); the next change into that state must show its
// GPU texture at once and read no file (UISystem asked Texture::load(), which decodes the file
// again for pixels it no longer holds: a hitch with synchronous loads, the Normal texture shown
// with Async Loading). A state texture still loading when its state comes shows once it has loaded.
// Solid-colour PNGs: every frame is identified by its centre pixel. glcore and Vulkan.

#include "Engine.h"
#include "Scene.h"
#include "component/ButtonComponent.h"
#include "component/UIComponent.h"
#include "object/Camera.h"
#include "object/ui/Button.h"
#include "pool/TextureDataPool.h"
#include "texture/TextureData.h"

#include "GpuEnvironment.h"
#include "Readback.h"
#include "TempDir.h"

#include "stb_image_write.h"

#include <gtest/gtest.h>

#include <array>
#include <cstdlib>
#include <memory>
#include <string>
#include <vector>

namespace ButtonStateTextureGpuTest_cpp {

using namespace jasperengine;
using namespace jasperengine::test;

namespace {

    struct ButtonStateRgba { uint8_t r, g, b, a; };
    constexpr ButtonStateRgba NORMAL_RED{230, 40, 30, 255};
    constexpr ButtonStateRgba DISABLED_GREEN{40, 230, 30, 255};

    void writeButtonStatePng(const std::string& path, ButtonStateRgba color, int size){
        std::vector<uint8_t> pixels((size_t)size * (size_t)size * 4);
        for (size_t i = 0; i < pixels.size(); i += 4){
            pixels[i] = color.r;
            pixels[i + 1] = color.g;
            pixels[i + 2] = color.b;
            pixels[i + 3] = color.a;
        }
        ASSERT_TRUE(stbi_write_png(path.c_str(), size, size, 4, pixels.data(), size * 4)) << path;
    }

    struct AsyncLoadingScope {
        bool was = Engine::isAsyncLoading();
        explicit AsyncLoadingScope(bool async){ Engine::setAsyncLoading(async); }
        ~AsyncLoadingScope(){ Engine::setAsyncLoading(was); }
    };

    class ButtonStateTextureGpu : public ::testing::Test {
    protected:
        TempDir dir;
        Scene scene;
        Camera camera{&scene};
        std::string normalPath;
        std::string disabledPath;

        void SetUp() override{
            JASPER_REQUIRE_GPU();
            GpuEnvironment::resetView();
            scene.setBackgroundColor(1.0f, 0.0f, 1.0f, 1.0f);
            camera.setType(CameraType::CAMERA_UI);
            camera.setPosition(0.0f, 0.0f, 1.0f);
            camera.activate();
            Engine::setScene(&scene);
        }

        void TearDown() override{
            Engine::removeScene(&scene);
            // a state texture asked for while its file still decoded leaves a finished load no Texture
            // claims; the files go with the test's folder, so their pool entries go with the test
            for (const std::string& path : {normalPath, disabledPath}){
                if (!path.empty())
                    TextureDataPool::remove(path);
            }
        }

        // a Sprite Swap Button over the centre, Normal red and Disabled green (a large Disabled
        // image when its decode must still run as its state comes)
        void makeButton(Button& button, int disabledSize = 16){
            normalPath = dir.file("normal.png").generic_string();
            disabledPath = dir.file("disabled.png").generic_string();
            writeButtonStatePng(normalPath, NORMAL_RED, 16);
            writeButtonStatePng(disabledPath, DISABLED_GREEN, disabledSize);
            button.setAnchorPreset(AnchorPreset::CENTER);
            button.setSize(256, 256);
            button.setTransition(ButtonTransition::SPRITE_SWAP);
            button.setTextureNormal(normalPath);
            button.setTextureDisabled(disabledPath);
        }

        ButtonStateRgba centre(){
            Framebuffer& target = GpuEnvironment::target();
            const int width = (int)target.getWidth(), height = (int)target.getHeight();
            std::vector<uint8_t> rgba;
            EXPECT_TRUE(readTexture(target.getRender().getColorTexture(), width, height, rgba));
            if (rgba.size() < (size_t)width * (size_t)height * 4)
                return ButtonStateRgba{0, 0, 0, 0};
            const size_t at = ((size_t)(height / 2) * (size_t)width + (size_t)(width / 2)) * 4;
            return ButtonStateRgba{rgba[at], rgba[at + 1], rgba[at + 2], rgba[at + 3]};
        }

        bool shows(ButtonStateRgba want){
            const ButtonStateRgba got = centre();
            return std::abs(got.r - want.r) <= 16 && std::abs(got.g - want.g) <= 16 && std::abs(got.b - want.b) <= 16;
        }

        // every texture load ended too: what a state change asks for next is decoded already
        bool drawsSettled(ButtonStateRgba want){
            return GpuEnvironment::runFrames([this, want](){ return TextureDataPool::getLoadingCount() == 0 && shows(want); }, 600);
        }

        // Disabled drawn once (uploaded, its CPU pixels freed), then back to Normal; the Disabled
        // texture's pool entry as the upload left it
        std::shared_ptr<std::array<TextureData,6>> drawDisabledOnceThenNormal(Button& button){
            button.setInteractable(false);
            EXPECT_TRUE(drawsSettled(DISABLED_GREEN)) << "the Disabled texture never drew";
            const std::string id = scene.getComponent<ButtonComponent>(button.getEntity()).textureDisabled.getId();
            std::shared_ptr<std::array<TextureData,6>> uploaded = TextureDataPool::get(id);
            EXPECT_NE(uploaded, nullptr) << "no pool entry for " << id;
            EXPECT_FALSE(TextureDataPool::hasTexturePixels(uploaded, 1)) << "drawn: its CPU pixels are freed after the upload";
            button.setInteractable(true);
            EXPECT_TRUE(drawsSettled(NORMAL_RED)) << "back to Normal never drew";
            return uploaded;
        }
    };

}

TEST_F(ButtonStateTextureGpu, AStateTextureOnTheGpuIsNotReadAgain){
    AsyncLoadingScope sync(false);
    Button button(&scene);
    makeButton(button);
    ASSERT_FALSE(HasFatalFailure());
    ASSERT_TRUE(drawsSettled(NORMAL_RED)) << "the Normal texture never drew";
    const std::shared_ptr<std::array<TextureData,6>> uploaded = drawDisabledOnceThenNormal(button);
    ASSERT_FALSE(HasFailure());
    const std::string id = scene.getComponent<ButtonComponent>(button.getEntity()).textureDisabled.getId();

    button.setInteractable(false);
    GpuEnvironment::drawFrames(1);
    EXPECT_EQ(scene.getComponent<UIComponent>(button.getEntity()).texture.getId(), id) << "the Disabled texture is on the GPU: shown at once";
    EXPECT_EQ(TextureDataPool::get(id), uploaded) << "the Disabled file was read and decoded again for the state change";
    EXPECT_FALSE(TextureDataPool::hasTexturePixels(TextureDataPool::get(id), 1)) << "the Disabled file's pixels are back on the CPU: decoded again";
    GpuEnvironment::drawFrames(1);
    EXPECT_TRUE(shows(DISABLED_GREEN));
}

TEST_F(ButtonStateTextureGpu, AStateTextureOnTheGpuShowsAtOnceWithAsyncLoading){
    AsyncLoadingScope async(true);
    Button button(&scene);
    makeButton(button);
    ASSERT_FALSE(HasFatalFailure());
    ASSERT_TRUE(drawsSettled(NORMAL_RED)) << "the Normal texture never drew";
    const std::shared_ptr<std::array<TextureData,6>> uploaded = drawDisabledOnceThenNormal(button);
    ASSERT_FALSE(HasFailure());
    const std::string id = scene.getComponent<ButtonComponent>(button.getEntity()).textureDisabled.getId();

    button.setInteractable(false);
    GpuEnvironment::drawFrames(1);
    EXPECT_EQ(scene.getComponent<UIComponent>(button.getEntity()).texture.getId(), id)
        << "the Disabled texture is on the GPU: shown at once, not the Normal one while its file is read again";
    GpuEnvironment::drawFrames(3);
    EXPECT_TRUE(shows(DISABLED_GREEN)) << "the Disabled state still shows the Normal texture";
    EXPECT_EQ(TextureDataPool::get(id), uploaded);
}

TEST_F(ButtonStateTextureGpu, AStateTextureStillLoadingShowsOnceLoaded){
    AsyncLoadingScope async(true);
    Button button(&scene);
    // Disabled before the first update: its load starts there and is still decoding when the
    // state is applied (a large image), so the Normal texture shows first
    makeButton(button, 1024);
    ASSERT_FALSE(HasFatalFailure());
    button.setInteractable(false);
    EXPECT_TRUE(drawsSettled(DISABLED_GREEN)) << "the Disabled texture loaded but never replaced the Normal one (no state change came)";
    EXPECT_EQ(scene.getComponent<UIComponent>(button.getEntity()).texture.getId(),
              scene.getComponent<ButtonComponent>(button.getEntity()).textureDisabled.getId());
}

}  // namespace ButtonStateTextureGpuTest_cpp
