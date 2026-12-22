// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// The two post passes the Looks need (docs/specs/VFX-visual-effects.md R40, AC23) on the headless
// device, over a sky of one colour (every pixel of the frame the same before the pass):
// library:duotone maps a white sky onto its light colour, and at amount 0 leaves it; library:halftone
// turns a flat grey into bright dots on dark paper, and at amount 0 leaves it. A scene that lists
// neither draws exactly the passes and pixels it drew before they were listed and removed again:
// they cost nothing unlisted.

#include "Engine.h"
#include "Scene.h"
#include "object/Camera.h"
#include "object/environment/Skybox.h"
#include "render/RenderStats.h"
#include "render/SystemRender.h"
#include "subsystem/RenderSystem.h"

#include "GpuEnvironment.h"
#include "LogCapture.h"
#include "Readback.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <string>
#include <vector>

namespace LookPassesGpuTest_cpp {

using namespace jasperengine;
using namespace jasperengine::test;

namespace {

    PostProcessPass lookPass(const char* shader) {
        PostProcessPass pass;
        pass.shader = shader;
        return pass;
    }

    // FNV-1a of a frame's pixels
    uint64_t lookPassesHash(const std::vector<uint8_t>& rgba) {
        uint64_t hash = 1469598103934665603ull;
        for (uint8_t byte : rgba) {
            hash ^= byte;
            hash *= 1099511628211ull;
        }
        return hash;
    }

    class LookPassesGpu : public ::testing::Test {
    protected:
        Scene scene;
        Camera camera{&scene};
        Skybox sky{&scene};

        void SetUp() override{
            GpuEnvironment::resetView();
            camera.setType(CameraType::CAMERA_PERSPECTIVE);
            camera.setPosition(0.0f, 0.0f, 0.0f);
            camera.setTarget(0.0f, 0.0f, -1.0f);
            camera.activate();
            sky.setColor(1.0f, 1.0f, 1.0f);
            Engine::setScene(&scene);
        }

        void TearDown() override{
            Engine::removeScene(&scene);
        }

        // the frame with these passes (their shaders built: runFrames waits for pending ones)
        std::vector<uint8_t> frame(const std::vector<PostProcessPass>& passes){
            scene.setPostProcessPasses(passes);
            Scene* current = &scene;
            EXPECT_TRUE(GpuEnvironment::runFrames([current](){
                return current->getSystem<RenderSystem>()->isAllLoaded();
            }));
            GpuEnvironment::drawFrames(3);
            Framebuffer& target = GpuEnvironment::target();
            std::vector<uint8_t> rgba;
            EXPECT_TRUE(readTexture(target.getRender().getColorTexture(), (int)target.getWidth(), (int)target.getHeight(), rgba));
            return rgba;
        }

        // the labels of the passes a frame with these passes draws
        std::vector<std::string> passLabels(const std::vector<PostProcessPass>& passes){
            frame(passes);
            // a reader asks for the passes' details: the frames after record them
            SystemRender::getPassList(SystemRender::FRAME_STATS_FRAME, false);
            GpuEnvironment::drawFrames(2);
            std::vector<std::string> labels;
            const PassList list = SystemRender::getPassList(SystemRender::FRAME_STATS_FRAME, false);
            for (const PassRecord& pass : list.passes)
                labels.push_back(pass.label);
            return labels;
        }

        static const uint8_t* centre(const std::vector<uint8_t>& rgba){
            Framebuffer& target = GpuEnvironment::target();
            const size_t x = target.getWidth() / 2;
            const size_t y = target.getHeight() / 2;
            return &rgba[(y * target.getWidth() + x) * 4];
        }
    };

}

TEST_F(LookPassesGpu, DuotoneMapsBrightnessOntoItsColours){
    JASPER_REQUIRE_GPU();
    PostProcessPass duotone = lookPass("library:duotone");
    duotone.setUniform("darkColor", Vector4(1.0f, 0.0f, 0.0f, 1.0f));
    duotone.setUniform("lightColor", Vector4(0.0f, 0.0f, 1.0f, 1.0f));
    std::vector<uint8_t> rgba = frame({duotone});
    ASSERT_FALSE(rgba.empty());
    const uint8_t* pixel = centre(rgba);
    // white is all brightness: the light colour
    EXPECT_LE((int)pixel[0], 2);
    EXPECT_LE((int)pixel[1], 2);
    EXPECT_GE((int)pixel[2], 253);

    duotone.setUniform("amount", 0.0f);
    rgba = frame({duotone});
    ASSERT_FALSE(rgba.empty());
    pixel = centre(rgba);
    EXPECT_GE((int)pixel[0], 253) << "amount 0 leaves the picture";
    EXPECT_GE((int)pixel[1], 253);
    EXPECT_GE((int)pixel[2], 253);
    EXPECT_NO_ENGINE_ERRORS();
}

TEST_F(LookPassesGpu, HalftoneDrawsDotsOnPaper){
    JASPER_REQUIRE_GPU();
    sky.setColor(0.2f, 0.2f, 0.2f);
    const std::vector<uint8_t> flat = frame({});
    ASSERT_FALSE(flat.empty());
    const int grey = centre(flat)[0];

    // 20-pixel cells on the 360-pixel view: paper (black) between dots of the lifted grey
    PostProcessPass halftone = lookPass("library:halftone");
    halftone.setUniform("size", 4.0f);
    std::vector<uint8_t> rgba = frame({halftone});
    ASSERT_EQ(rgba.size(), flat.size());
    size_t dark = 0;
    size_t bright = 0;
    const size_t pixels = rgba.size() / 4;
    for (size_t i = 0; i < pixels; i++) {
        const int value = rgba[i * 4];
        if (value < 16) dark++;
        if (value > grey + 40) bright++;
    }
    EXPECT_GT(dark, pixels / 10) << "paper between the dots (grey " << grey << ")";
    EXPECT_GT(bright, pixels / 20) << "dots brighter than the grey (grey " << grey << ")";

    halftone.setUniform("amount", 0.0f);
    rgba = frame({halftone});
    ASSERT_EQ(rgba.size(), flat.size());
    int worst = 0;
    for (size_t i = 0; i < rgba.size(); i++)
        worst = std::max(worst, std::abs((int)rgba[i] - (int)flat[i]));
    EXPECT_LE(worst, 1) << "amount 0 leaves the picture";
    EXPECT_NO_ENGINE_ERRORS();
}

// AC23: a listed pass draws; once the list is empty again the frame has the passes and pixels it
// had before any was listed
TEST_F(LookPassesGpu, UnlistedPassesCostNothing){
    JASPER_REQUIRE_GPU();
    const std::vector<std::string> baseline = passLabels({});
    ASSERT_FALSE(baseline.empty()) << "no pass was recorded for the frame";
    const uint64_t baselineImage = lookPassesHash(frame({}));

    const std::vector<std::string> listed = passLabels({lookPass("library:halftone"), lookPass("library:duotone")});
    EXPECT_GT(listed.size(), baseline.size()) << "the listed passes draw";

    const std::vector<std::string> removed = passLabels({});
    EXPECT_EQ(removed, baseline);
    EXPECT_EQ(lookPassesHash(frame({})), baselineImage) << "other pixels than before the passes were listed";
    EXPECT_NO_ENGINE_ERRORS();
}

}  // namespace LookPassesGpuTest_cpp
