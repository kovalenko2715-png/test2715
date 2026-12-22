// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

// Debug Draw on the headless device (docs/specs/script-debugging.md AC4, R3, R9, R28): a depth-tested
// line behind a wall is hidden, an on-top one is drawn over it, a depth-tested one in front shows;
// a wire sphere and a text label draw where they are projected; hidden (the Gizmos toggle) nothing
// draws. Unlit, so a pixel is a line's colour or the wall's.

#include "Engine.h"
#include "Scene.h"
#include "debug/DebugDraw.h"
#include "object/Camera.h"
#include "object/Primitive.h"
#include "subsystem/RenderSystem.h"
#include "texture/Material.h"

#include "GpuEnvironment.h"
#include "ImageCompare.h"
#include "LogCapture.h"
#include "Readback.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <vector>

namespace DebugDrawGpuTest_cpp {

using namespace jasperengine;
using namespace jasperengine::test;

namespace {

    Material unlit(float r, float g, float b){
        Material material;
        material.baseColorFactor = Vector4(r, g, b, 1.0f);
        material.metallicFactor = 0.0f;
        material.roughnessFactor = 1.0f;
        material.lighting = MaterialLighting::NONE;
        return material;
    }

    class DebugDrawGpu : public ::testing::Test {
    protected:
        Scene scene;
        Camera camera{&scene};

        void SetUp() override{
            GpuEnvironment::resetView();
            scene.setBackgroundColor(0.0f, 0.0f, 0.0f, 1.0f);
            camera.setType(CameraType::CAMERA_PERSPECTIVE);
            camera.setPosition(0.0f, 0.0f, 0.0f);
            camera.setTarget(0.0f, 0.0f, -1.0f);
            camera.setFarClip(200.0f);
            camera.activate();
            Engine::setScene(&scene);
            DebugDraw::setActive(true);
            DebugDraw::setVisible(true);
        }

        void TearDown() override{
            DebugDraw::clear();
            DebugDraw::setActive(false);
            DebugDraw::setVisible(true);
            Engine::removeScene(&scene);
        }

        std::vector<uint8_t> frame(int& width, int& height){
            Scene* current = &scene;
            EXPECT_TRUE(GpuEnvironment::runFrames([current](){ return current->getSystem<RenderSystem>()->isAllLoaded(); }, 600));
            GpuEnvironment::drawFrames(3);
            Framebuffer& target = GpuEnvironment::target();
            width = (int)target.getWidth();
            height = (int)target.getHeight();
            std::vector<uint8_t> rgba;
            readTexture(target.getRender().getColorTexture(), width, height, rgba);
            return rgba;
        }

        bool project(const Vector3& world, int& x, int& y){
            const Vector4 clip = camera.getViewProjectionMatrix() * Vector4(world.x, world.y, world.z, 1.0f);
            if (clip.w <= 0.0f)
                return false;
            x = (int)std::lround((clip.x / clip.w * 0.5f + 0.5f) * (float)GpuEnvironment::target().getWidth());
            y = (int)std::lround((1.0f - (clip.y / clip.w * 0.5f + 0.5f)) * (float)GpuEnvironment::target().getHeight());
            return true;
        }

        // a pixel of that dominant channel within 2 px of the point (hairlines rasterise to 1 px)
        bool near(const std::vector<uint8_t>& rgba, int width, int height, const Vector3& world, int channel){
            int cx = 0, cy = 0;
            if (!project(world, cx, cy)) return false;
            for (int y = cy - 2; y <= cy + 2; y++){
                for (int x = cx - 2; x <= cx + 2; x++){
                    if (x < 0 || y < 0 || x >= width || y >= height) continue;
                    const uint8_t* p = &rgba[((size_t)y * width + x) * 4];
                    const int others = channel == 0 ? std::max(p[1], p[2]) : channel == 1 ? std::max(p[0], p[2]) : std::max(p[0], p[1]);
                    if (p[channel] > 150 && others < 90) return true;
                }
            }
            return false;
        }
    };

}

TEST_F(DebugDrawGpu, DepthTestedLinesHideBehindTheSceneAndOnTopOnesDoNot){
    JASPER_REQUIRE_GPU();
    Primitive wall(&scene);
    wall.createBox(20.0f, 20.0f, 0.2f);
    wall.setPosition(0.0f, 0.0f, -5.1f);
    wall.setMaterial(unlit(0.3f, 0.3f, 0.3f));

    DebugDrawStyle style;
    style.duration = -1.0f;
    style.color = Vector4(1.0f, 0.0f, 0.0f, 1.0f);
    DebugDraw::line(&scene, Vector3(-2.0f, 1.0f, -8.0f), Vector3(2.0f, 1.0f, -8.0f), style);      // behind: hidden
    style.color = Vector4(0.0f, 1.0f, 0.0f, 1.0f);
    style.depthTest = false;
    DebugDraw::line(&scene, Vector3(-2.0f, -1.0f, -8.0f), Vector3(2.0f, -1.0f, -8.0f), style);    // behind, on top
    style.color = Vector4(0.0f, 0.0f, 1.0f, 1.0f);
    style.depthTest = true;
    DebugDraw::line(&scene, Vector3(-1.0f, 0.0f, -4.0f), Vector3(1.0f, 0.0f, -4.0f), style);      // in front
    style.color = Vector4(1.0f, 0.0f, 0.0f, 1.0f);
    style.depthTest = false;
    DebugDraw::wireSphere(&scene, Vector3(-1.5f, 1.2f, -4.0f), 0.3f, style);
    DebugDraw::text(&scene, Vector3(1.5f, 1.2f, -4.0f), "AB", style);

    int width = 0, height = 0;
    std::vector<uint8_t> rgba = frame(width, height);
    ASSERT_EQ(rgba.size(), (size_t)width * height * 4);
    EXPECT_FALSE(near(rgba, width, height, Vector3(0.0f, 1.0f, -8.0f), 0)) << "a depth-tested line behind the wall shows";
    EXPECT_TRUE(near(rgba, width, height, Vector3(0.0f, -1.0f, -8.0f), 1)) << "an on-top line behind the wall is hidden";
    EXPECT_TRUE(near(rgba, width, height, Vector3(0.0f, 0.0f, -4.0f), 2)) << "a depth-tested line in front is hidden";
    // the sphere's circle in the view plane passes through its rightmost point
    EXPECT_TRUE(near(rgba, width, height, Vector3(-1.2f, 1.2f, -4.0f), 0)) << "the wire sphere is not drawn";
    // the label: strokes about 2.5 % of the view tall around its anchor, not a dot
    int labelX = 0, labelY = 0;
    ASSERT_TRUE(project(Vector3(1.5f, 1.2f, -4.0f), labelX, labelY));
    int labelPixels = 0;
    for (int y = std::max(0, labelY - 20); y < std::min(height, labelY + 4); y++){
        for (int x = std::max(0, labelX - 20); x < std::min(width, labelX + 20); x++){
            const uint8_t* p = &rgba[((size_t)y * width + x) * 4];
            labelPixels += (p[0] > 150 && p[1] < 90 && p[2] < 90) ? 1 : 0;
        }
    }
    EXPECT_GT(labelPixels, 15) << "the text label is not drawn at its size";
    EXPECT_GOLDEN("debug_draw");

    // the Gizmos toggle: nothing drawn, shapes kept
    DebugDraw::setVisible(false);
    rgba = frame(width, height);
    EXPECT_FALSE(near(rgba, width, height, Vector3(0.0f, -1.0f, -8.0f), 1)) << "hidden shapes drew";
    EXPECT_FALSE(near(rgba, width, height, Vector3(0.0f, 0.0f, -4.0f), 2)) << "hidden shapes drew";
    EXPECT_EQ(DebugDraw::shapeCount(&scene), 5u);
    EXPECT_NO_ENGINE_ERRORS();
}

}  // namespace DebugDrawGpuTest_cpp
