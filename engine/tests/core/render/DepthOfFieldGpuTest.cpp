// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// Depth of field on the headless device (docs/specs/depth-of-field.md AC1-AC4, issue #74): what
// lies away from the focus distance blurs, what is at it stays sharp, a sharp object leaves no
// halo on the blurred background around it, and the near blur follows its switch. The scenes are
// unlit black boxes over a white background (the background is at the far plane: blurred when
// the focus is nearer), so a pixel moves only by the blur.

#include "Engine.h"
#include "Scene.h"
#include "SceneSettings.h"
#include "object/Camera.h"
#include "object/Primitive.h"
#include "subsystem/RenderSystem.h"
#include "texture/Material.h"

#include "GpuEnvironment.h"
#include "LogCapture.h"
#include "Readback.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <memory>
#include <vector>

namespace DepthOfFieldGpuTest_cpp {

using namespace jasperengine;
using namespace jasperengine::test;

namespace {

    struct DofFrame {
        int width = 0;
        int height = 0;
        std::vector<uint8_t> rgba;

        bool valid() const{
            return width > 0 && height > 0 && rgba.size() == (size_t)width * height * 4;
        }
        double luma(int x, int y) const{
            x = std::clamp(x, 0, width - 1);
            y = std::clamp(y, 0, height - 1);
            const uint8_t* p = &rgba[((size_t)y * width + x) * 4];
            return ((double)p[0] + (double)p[1] + (double)p[2]) / 3.0;
        }
        // the brightest minus the darkest pixel of a row span
        double contrast(int x0, int x1, int y) const{
            double low = 255.0, high = 0.0;
            for (int x = x0; x <= x1; x++){
                low = std::min(low, luma(x, y));
                high = std::max(high, luma(x, y));
            }
            return high - low;
        }
    };

    Material dofBlack(){
        Material material;
        material.baseColorFactor = Vector4(0.0f, 0.0f, 0.0f, 1.0f);
        material.metallicFactor = 0.0f;
        material.roughnessFactor = 1.0f;
        material.lighting = MaterialLighting::NONE;
        return material;
    }

    class DepthOfFieldGpu : public ::testing::Test {
    protected:
        Scene scene;
        Camera camera{&scene};
        std::vector<std::unique_ptr<Primitive>> boxes;

        void SetUp() override{
            GpuEnvironment::resetView();
            scene.setBackgroundColor(1.0f, 1.0f, 1.0f, 1.0f);
            camera.setType(CameraType::CAMERA_PERSPECTIVE);
            camera.setPosition(0.0f, 0.0f, 0.0f);
            camera.setTarget(0.0f, 0.0f, -1.0f);
            camera.setFarClip(100.0f);
            camera.activate();
            Engine::setScene(&scene);
        }

        void TearDown() override{
            boxes.clear();
            Engine::removeScene(&scene);
        }

        // a black box of size w x h x d centred at (x, y, z)
        void addBox(float x, float y, float z, float w, float h, float d){
            boxes.push_back(std::make_unique<Primitive>(&scene));
            Primitive& box = *boxes.back();
            box.createBox(w, h, d);
            box.setPosition(x, y, z);
            box.setMaterial(dofBlack());
        }

        // vertical black stripes, period 2 w, between x0 and x1 at depth z
        void addStripes(float x0, float x1, float z, float w){
            for (float x = x0; x + w <= x1; x += 2.0f * w)
                addBox(x + 0.5f * w, 0.0f, z, w, 6.0f, 0.1f);
        }

        DofFrame frameWith(const PostProcessingSettings& settings){
            scene.setPostProcessing(settings);
            Scene* current = &scene;
            EXPECT_TRUE(GpuEnvironment::runFrames([current](){ return current->getSystem<RenderSystem>()->isAllLoaded(); }, 600));
            GpuEnvironment::drawFrames(3);
            Framebuffer& target = GpuEnvironment::target();
            DofFrame frame;
            frame.width = (int)target.getWidth();
            frame.height = (int)target.getHeight();
            if (!readTexture(target.getRender().getColorTexture(), frame.width, frame.height, frame.rgba))
                frame.rgba.clear();
            return frame;
        }

        // the target pixel a world point is drawn at (rows top first)
        bool project(const Vector3& world, int& x, int& y){
            const Vector4 clip = camera.getViewProjectionMatrix() * Vector4(world.x, world.y, world.z, 1.0f);
            if (clip.w <= 0.0f)
                return false;
            const float width = (float)GpuEnvironment::target().getWidth();
            const float height = (float)GpuEnvironment::target().getHeight();
            x = (int)std::lround((clip.x / clip.w * 0.5f + 0.5f) * width);
            y = (int)std::lround((1.0f - (clip.y / clip.w * 0.5f + 0.5f)) * height);
            return x >= 0 && y >= 0 && x < (int)width && y < (int)height;
        }

        static PostProcessingSettings depthOfField(float focus, bool nearBlur){
            PostProcessingSettings settings;
            settings.depthOfFieldEnabled = true;
            settings.depthOfFieldFocusDistance = focus;
            settings.depthOfFieldFocusRange = 1.0f;
            settings.depthOfFieldFalloff = 2.0f;
            settings.depthOfFieldRadius = 2.0f;
            settings.depthOfFieldNearBlur = nearBlur;
            return settings;
        }
    };

}

// AC1: stripes far behind the focus lose their contrast; a box at the focus keeps its sharp edge
TEST_F(DepthOfFieldGpu, BlursAwayFromTheFocus){
    JASPER_REQUIRE_GPU();
    addStripes(-7.0f, -1.5f, -20.0f, 0.3f);
    addBox(0.6f, 0.0f, -3.0f, 0.8f, 0.8f, 0.5f);
    int stripeLeft = 0, stripeRight = 0, row = 0, unused = 0;
    ASSERT_TRUE(project(Vector3(-5.0f, 0.0f, -20.0f), stripeLeft, row));
    ASSERT_TRUE(project(Vector3(-2.5f, 0.0f, -20.0f), stripeRight, unused));
    // the box's right front edge: right of the camera, its left side face is in view beside its
    // left front edge, its right one is not
    int boxEdge = 0, boxRow = 0;
    ASSERT_TRUE(project(Vector3(1.0f, 0.0f, -2.75f), boxEdge, boxRow));

    const DofFrame off = frameWith(PostProcessingSettings());
    const DofFrame on = frameWith(depthOfField(3.0f, true));
    ASSERT_TRUE(off.valid() && on.valid());
    const double sharpStripes = off.contrast(stripeLeft, stripeRight, row);
    const double blurredStripes = on.contrast(stripeLeft, stripeRight, row);
    // the box's edge: white a few pixels outside, dark inside, in both frames
    const double edgeOff = off.luma(boxEdge + 4, boxRow) - off.luma(boxEdge - 4, boxRow);
    const double edgeOn = on.luma(boxEdge + 4, boxRow) - on.luma(boxEdge - 4, boxRow);
    std::printf("[measured] far stripes' contrast %.1f -> %.1f; focused box edge %.1f -> %.1f\n", sharpStripes, blurredStripes, edgeOff,
                edgeOn);
    EXPECT_GE(sharpStripes, 200.0) << "the stripes are not drawn";
    EXPECT_LE(blurredStripes, 0.5 * sharpStripes) << "the far stripes are not blurred";
    EXPECT_GE(edgeOff, 200.0) << "the box is not drawn";
    EXPECT_GE(edgeOn, edgeOff - 12.0) << "the box at the focus distance lost its edge";
    EXPECT_NO_ENGINE_ERRORS();
}

// AC2: around a sharp black box the blurred white background stays white (the chain weights each
// pixel by its own blur); the whole-screen blur, which does not, darkens it (the control)
TEST_F(DepthOfFieldGpu, SharpObjectLeavesNoHaloOnTheBackground){
    JASPER_REQUIRE_GPU();
    addBox(0.0f, 0.0f, -3.0f, 0.8f, 0.8f, 0.5f);
    int edge = 0, row = 0;
    ASSERT_TRUE(project(Vector3(0.4f, 0.0f, -2.75f), edge, row));

    const DofFrame on = frameWith(depthOfField(3.0f, true));
    PostProcessingSettings blur;
    blur.blurEnabled = true;
    blur.blurRadius = 2.0f;
    blur.blurIntensity = 1.0f;
    const DofFrame blurred = frameWith(blur);
    ASSERT_TRUE(on.valid() && blurred.valid());
    double darkest = 255.0, darkestBlur = 255.0;
    for (int dx = 4; dx <= 12; dx++){
        darkest = std::min(darkest, on.luma(edge + dx, row));
        darkestBlur = std::min(darkestBlur, blurred.luma(edge + dx, row));
    }
    std::printf("[measured] background 4-12 px outside the focused box: depth of field %.1f, whole-screen blur %.1f\n", darkest,
                darkestBlur);
    EXPECT_GE(darkest, 245.0) << "a dark halo around the sharp box";
    EXPECT_LE(darkestBlur, 230.0) << "the control (the whole-screen blur) shows no halo: the measure sees nothing";
    EXPECT_NO_ENGINE_ERRORS();
}

// AC3: stripes nearer than the sharp range blur with Near Blur on and stay sharp with it off
TEST_F(DepthOfFieldGpu, NearBlurFollowsItsSwitch){
    JASPER_REQUIRE_GPU();
    addStripes(-1.0f, 1.0f, -1.5f, 0.06f);
    int left = 0, right = 0, row = 0, unused = 0;
    ASSERT_TRUE(project(Vector3(-0.6f, 0.0f, -1.45f), left, row));
    ASSERT_TRUE(project(Vector3(0.6f, 0.0f, -1.45f), right, unused));

    const DofFrame sharp = frameWith(depthOfField(8.0f, false));
    const DofFrame near = frameWith(depthOfField(8.0f, true));
    ASSERT_TRUE(sharp.valid() && near.valid());
    const double sharpContrast = sharp.contrast(left, right, row);
    const double nearContrast = near.contrast(left, right, row);
    std::printf("[measured] near stripes' contrast: near blur off %.1f, on %.1f\n", sharpContrast, nearContrast);
    EXPECT_GE(sharpContrast, 200.0) << "near blur off still blurs what is in front";
    EXPECT_LE(nearContrast, 0.5 * sharpContrast) << "near blur on leaves what is in front sharp";
    EXPECT_NO_ENGINE_ERRORS();
}

}  // namespace DepthOfFieldGpuTest_cpp
