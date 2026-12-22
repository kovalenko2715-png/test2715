// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// A Sprite's frame on the headless device (docs/specs/S63-saved-output-determinism.md R1): the
// generated code holds a frame as it was authored, so a frame in pixels has to draw what the same
// frame normalised draws, also when it was chosen before the texture's size was known. A .material
// file's material set on sprites of different textures leaves each its own (#978).

#include "Engine.h"
#include "Scene.h"
#include "component/SpriteComponent.h"
#include "object/Camera.h"
#include "object/Sprite.h"
#include "subsystem/RenderSystem.h"
#include "texture/Material.h"
#include "texture/TextureData.h"

#include "GpuEnvironment.h"
#include "LogCapture.h"
#include "Readback.h"

#include <gtest/gtest.h>

#include <cstdlib>
#include <vector>

namespace SpriteFramesGpuTest_cpp {

using namespace jasperengine;
using namespace jasperengine::test;

namespace {

    const int SHEET_WIDTH = 64;
    const int SHEET_HEIGHT = 32;

    class SpriteFramesGpu : public ::testing::Test {
    protected:
        Scene scene;
        Camera camera{&scene};
        // two cells of 32 x 32: red, then green
        std::vector<uint8_t> pixels;

        void SetUp() override{
            scene.setBackgroundColor(0.0f, 0.0f, 0.0f, 1.0f);
            camera.activate();
            Engine::setScene(&scene);
            pixels.assign((size_t)SHEET_WIDTH * SHEET_HEIGHT * 4, 255);
            for (int y = 0; y < SHEET_HEIGHT; y++){
                for (int x = 0; x < SHEET_WIDTH; x++){
                    uint8_t* p = &pixels[((size_t)y * SHEET_WIDTH + x) * 4];
                    p[0] = x < SHEET_WIDTH / 2 ? 255 : 0;
                    p[1] = x < SHEET_WIDTH / 2 ? 0 : 255;
                    p[2] = 0;
                }
            }
        }

        void TearDown() override{
            Engine::removeScene(&scene);
        }

        TextureData sheet(){
            return TextureData(SHEET_WIDTH, SHEET_HEIGHT, (unsigned int)pixels.size(), ColorFormat::RGBA, 4, pixels.data());
        }

        // over the whole canvas, whatever its size: the frame fills the target
        void place(Sprite& sprite){
            sprite.setSize(8000, 8000);
            sprite.setPivotPreset(PivotPreset::CENTER);
            sprite.setPosition(0.0f, 0.0f, 0.0f);
        }

        std::vector<uint8_t> draw(){
            Scene* current = &scene;
            EXPECT_TRUE(GpuEnvironment::runFrames([current](){
                return current->getSystem<RenderSystem>()->isAllLoaded();
            }));
            GpuEnvironment::drawFrames(2);
            Framebuffer& target = GpuEnvironment::target();
            std::vector<uint8_t> rgba;
            readTexture(target.getRender().getColorTexture(), (int)target.getWidth(), (int)target.getHeight(), rgba);
            return rgba;
        }

        void expectGreenMiddle(const std::vector<uint8_t>& rgba){
            Framebuffer& target = GpuEnvironment::target();
            const size_t middle = ((size_t)target.getHeight() / 2 * target.getWidth() + target.getWidth() / 2) * 4;
            ASSERT_GT(rgba.size(), middle + 2);
            EXPECT_LT(rgba[middle], 40) << "the frame's cell is the sheet's second";
            EXPECT_GT(rgba[middle + 1], 200) << "the frame's cell is the sheet's second";
        }
    };

}

TEST_F(SpriteFramesGpu, AFrameInPixelsDrawsWhatTheNormalisedFrameDraws){
    JASPER_REQUIRE_GPU();
    Sprite sprite(&scene);
    sprite.setTexture("sprite-frames-sheet", sheet());
    place(sprite);

    sprite.addFrame("pixels", 32.0f, 0.0f, 32.0f, 32.0f);
    sprite.setFrame("pixels");
    const std::vector<uint8_t> inPixels = draw();
    expectGreenMiddle(inPixels);

    sprite.addFrame("normalised", 0.5f, 0.0f, 0.5f, 1.0f);
    sprite.setFrame("normalised");
    EXPECT_TRUE(draw() == inPixels);
    EXPECT_NO_ENGINE_ERRORS();
}

// what a game does when it shows a frame before its texture finished loading
TEST_F(SpriteFramesGpu, AFrameChosenBeforeTheTextureSizeIsKnownDrawsTheSame){
    JASPER_REQUIRE_GPU();
    Sprite loaded(&scene);
    loaded.setTexture("sprite-frames-sheet", sheet());
    place(loaded);
    loaded.addFrame("pixels", 32.0f, 0.0f, 32.0f, 32.0f);
    loaded.setFrame("pixels");
    const std::vector<uint8_t> expected = draw();
    expectGreenMiddle(expected);
    loaded.setVisible(false);

    Sprite waiting(&scene);
    place(waiting);
    waiting.addFrame("pixels", 32.0f, 0.0f, 32.0f, 32.0f);
    waiting.setFrame("pixels");
    EXPECT_TRUE(scene.getComponent<SpriteComponent>(waiting.getEntity()).needUpdateFrameRect) << "no texture yet: the frame waits for its size";
    waiting.setTexture("sprite-frames-sheet", sheet());

    EXPECT_TRUE(draw() == expected);
    EXPECT_FALSE(scene.getComponent<SpriteComponent>(waiting.getEntity()).needUpdateFrameRect);
    EXPECT_NO_ENGINE_ERRORS();
}

namespace {

    // a solid colour image of 4 x 4
    TextureData solid(std::vector<uint8_t>& storage, uint8_t r, uint8_t g, uint8_t b){
        storage.clear();
        for (int i = 0; i < 16; i++){
            storage.insert(storage.end(), {r, g, b, 255});
        }
        return TextureData(4, 4, (unsigned int)storage.size(), ColorFormat::RGBA, 4, storage.data());
    }

    // the middle pixel is the primary colour `rgb` (each channel 0 or 255, within a margin)
    bool middleIs(const std::vector<uint8_t>& rgba, const std::vector<int>& rgb){
        Framebuffer& target = GpuEnvironment::target();
        const size_t middle = ((size_t)target.getHeight() / 2 * target.getWidth() + target.getWidth() / 2) * 4;
        if (rgba.size() <= middle + 2)
            return false;
        for (size_t c = 0; c < 3; c++){
            if (std::abs((int)rgba[middle + c] - rgb[c]) > 40)
                return false;
        }
        return true;
    }

}

// #978: one .material serves sprites of different textures (Unity's SpriteRenderer feeds its sprite
// per renderer); a sprite without a texture of its own takes the file's
TEST_F(SpriteFramesGpu, ASharedMaterialKeepsEachSpritesTexture){
    JASPER_REQUIRE_GPU();
    std::vector<uint8_t> redPixels, greenPixels, bluePixels;
    Material shared;
    shared.name = "materials/Shared.material";
    shared.baseColorTexture.setData("shared-material-blue", solid(bluePixels, 0, 0, 255));

    Sprite red(&scene);
    red.setTexture("shared-material-red", solid(redPixels, 255, 0, 0));
    place(red);
    Sprite green(&scene);
    green.setTexture("shared-material-green", solid(greenPixels, 0, 255, 0));
    place(green);
    Sprite bare(&scene);
    place(bare);
    red.setMaterial(shared);
    green.setMaterial(shared);
    bare.setMaterial(shared);
    EXPECT_EQ(red.getMaterial().name.path, shared.name.path) << "the link is the file's";

    green.setVisible(false);
    bare.setVisible(false);
    EXPECT_TRUE(middleIs(draw(), {255, 0, 0})) << "the red sprite keeps its texture";
    red.setVisible(false);
    green.setVisible(true);
    EXPECT_TRUE(middleIs(draw(), {0, 255, 0})) << "the green sprite keeps its texture";
    green.setVisible(false);
    bare.setVisible(true);
    EXPECT_TRUE(middleIs(draw(), {0, 0, 255})) << "a sprite without a texture takes the file's";
    EXPECT_NO_ENGINE_ERRORS();
}

}  // namespace SpriteFramesGpuTest_cpp
