// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// #1078: what the tests of an <img> showing a camera's target (UIElement::setTexture) share: a
// render-to-texture camera of 64 x 32 texels far from the main view (x = 5000), seeing three
// sprites, one a quadrant of its image: top left opaque red, top right opaque green, bottom left
// blue at 50% alpha, bottom right nothing (the scene's background). The pattern is asymmetric on
// both axes, so a flipped or mirrored image shows.

#ifndef HTMLUI_TEST_CAMERA_IMAGE_COMMON_H
#define HTMLUI_TEST_CAMERA_IMAGE_COMMON_H

#include "harness/Readback.h"

#include "Scene.h"
#include "object/Camera.h"
#include "object/Sprite.h"
#include "texture/Framebuffer.h"
#include "texture/TextureData.h"

#include <gtest/gtest.h>

#include <cstdint>
#include <cstdlib>
#include <memory>
#include <vector>

namespace jasperengine { namespace test {

    class CameraImageRig {
    public:
        static constexpr int kWidth = 64;
        static constexpr int kHeight = 32;
        static constexpr float kOffsetX = 5000.0f;
        enum Quadrant { TOP_LEFT, TOP_RIGHT, BOTTOM_LEFT, BOTTOM_RIGHT };

        explicit CameraImageRig(Scene* scene){
            camera.reset(new Camera(scene));
            camera->setType(CameraType::CAMERA_ORTHO);
            camera->setAutoResize(false);
            // world x 5000..5064, y 0..32 (y up)
            camera->setPosition(kOffsetX + 32.0f, 16.0f, 10.0f);
            camera->setTarget(kOffsetX + 32.0f, 16.0f, 0.0f);
            camera->setOrtho(-32.0f, 32.0f, -16.0f, 16.0f, 0.1f, 100.0f);
            camera->setRenderToTexture(true);
            camera->setFramebufferSize(kWidth, kHeight);
            camera->setFramebufferFilter(TextureFilter::NEAREST);
            const float colors[3][4] = {{1.0f, 0.0f, 0.0f, 1.0f}, {0.0f, 1.0f, 0.0f, 1.0f}, {0.0f, 0.0f, 1.0f, 0.5f}};
            const float centers[3][2] = {{16.0f, 24.0f}, {48.0f, 24.0f}, {16.0f, 8.0f}};
            for (int i = 0; i < 3; i++){
                sprites[i].reset(new Sprite(scene));
                sprites[i]->setTexture("camera-image|white", white());
                sprites[i]->setPivotPreset(PivotPreset::CENTER);
                sprites[i]->setSize(32, 16);
                sprites[i]->setColor(colors[i][0], colors[i][1], colors[i][2], colors[i][3]);
                sprites[i]->setPosition(kOffsetX + centers[i][0], centers[i][1], 0.0f);
            }
        }

        Camera& getCamera(){ return *camera; }
        Framebuffer* framebuffer(){ return camera ? camera->getFramebuffer() : nullptr; }
        Sprite& sprite(Quadrant quadrant){ return *sprites[quadrant]; }
        // the camera's entity goes (its framebuffer with it)
        void destroyCamera(){ camera.reset(); }

        // the target's texels, rows top first
        bool read(std::vector<uint8_t>& rgba){
            Framebuffer* target = framebuffer();
            return target && target->isCreated() &&
                   readTexture(target->getRender().getColorTexture(), (int)target->getWidth(), (int)target->getHeight(), rgba);
        }

        // the texel at a quadrant's centre
        static const uint8_t* texel(const std::vector<uint8_t>& rgba, Quadrant quadrant){
            const int x = (quadrant == TOP_RIGHT || quadrant == BOTTOM_RIGHT) ? 48 : 16;
            const int y = (quadrant == BOTTOM_LEFT || quadrant == BOTTOM_RIGHT) ? 24 : 8;
            return &rgba[((size_t)y * kWidth + (size_t)x) * 4];
        }

        // the colour a premultiplied texel drawn at opacity over an opaque colour gives
        static void over(const uint8_t* texel, float opacity, const int under[3], int out[3]){
            const float alpha = texel[3] / 255.0f * opacity;
            for (int c = 0; c < 3; c++)
                out[c] = (int)(texel[c] * opacity + (1.0f - alpha) * (float)under[c] + 0.5f);
        }

    private:
        static TextureData white(){
            static const std::vector<uint8_t> pixels(4 * 4 * 4, 255);
            return TextureData(4, 4, 4 * 4 * 4, ColorFormat::RGBA, 4, (void*)pixels.data());
        }

        std::unique_ptr<Camera> camera;
        std::unique_ptr<Sprite> sprites[3];
    };

} }

#endif //HTMLUI_TEST_CAMERA_IMAGE_COMMON_H
