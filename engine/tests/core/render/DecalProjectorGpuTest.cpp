// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

// The Decal Projector on the headless device (docs/specs/decal-projector.md AC2-AC4, issue #584):
// a projector against a wall draws its Mesh's material on the wall inside its box and nowhere
// else, with no depth pre-pass, without z-fighting near and far, and follows the projector when it
// moves. Unlit materials, so a pixel is the decal's colour or the wall's.

#include "Engine.h"
#include "Scene.h"
#include "component/DecalProjectorComponent.h"
#include "component/MeshComponent.h"
#include "object/Camera.h"
#include "object/DecalProjector.h"
#include "object/GameObject.h"
#include "object/Primitive.h"
#include "subsystem/RenderSystem.h"
#include "texture/Material.h"

#include "GpuEnvironment.h"
#include "LogCapture.h"
#include "Readback.h"

#include <gtest/gtest.h>

#include <cmath>
#include <cstdlib>
#include <cstdint>
#include <cstdio>
#include <vector>

namespace DecalProjectorGpuTest_cpp {

using namespace jasperengine;
using namespace jasperengine::test;

namespace {

    Material decalUnlit(float r, float g, float b){
        Material material;
        material.baseColorFactor = Vector4(r, g, b, 1.0f);
        material.metallicFactor = 0.0f;
        material.roughnessFactor = 1.0f;
        material.lighting = MaterialLighting::NONE;
        return material;
    }

    class DecalProjectorGpu : public ::testing::Test {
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
        }

        void TearDown() override{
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

        static bool isRed(const std::vector<uint8_t>& rgba, int width, int x, int y){
            const uint8_t* p = &rgba[((size_t)y * width + x) * 4];
            return p[0] > 200 && p[1] < 40 && p[2] < 40;
        }
        static bool isGrey(const std::vector<uint8_t>& rgba, int width, int x, int y){
            const uint8_t* p = &rgba[((size_t)y * width + x) * 4];
            // (linear 0.5, display-encoded: about 186)
            return p[0] > 120 && p[0] < 230 && std::abs((int)p[0] - (int)p[1]) < 8 && std::abs((int)p[0] - (int)p[2]) < 8;
        }

        // the share of red pixels over the decal's projected square (inset by 2 px)
        double redShare(const std::vector<uint8_t>& rgba, int width, const Vector3& centre, float half){
            int x0 = 0, y0 = 0, x1 = 0, y1 = 0;
            EXPECT_TRUE(project(centre + Vector3(-half, half, 0.0f), x0, y0));
            EXPECT_TRUE(project(centre + Vector3(half, -half, 0.0f), x1, y1));
            int red = 0, total = 0;
            for (int y = y0 + 2; y <= y1 - 2; y++){
                for (int x = x0 + 2; x <= x1 - 2; x++){
                    total++;
                    red += isRed(rgba, width, x, y) ? 1 : 0;
                }
            }
            return total > 0 ? (double)red / total : 0.0;
        }
    };

}

// AC2, AC3: on a wall at 3 m and at 60 m the decal's square is wholly red (no wall showing through:
// no z-fighting), the wall beside it grey, and no depth pre-pass ran for it
TEST_F(DecalProjectorGpu, DrawsOnTheWallWithoutZFighting){
    JASPER_REQUIRE_GPU();
    for (const float distance : {3.0f, 60.0f}){
        SCOPED_TRACE(distance);
        Primitive wall(&scene);
        wall.createBox(400.0f, 400.0f, 0.2f);
        wall.setPosition(0.0f, 0.0f, -distance - 0.1f);
        wall.setMaterial(decalUnlit(0.5f, 0.5f, 0.5f));
        GameObject holder(&scene);
        holder.setPosition(0.0f, 0.0f, -distance);
        DecalProjector projector(&scene, holder.getEntity());
        const float half = distance * 0.1f;
        projector.setSize(Vector3(2.0f * half, 2.0f * half, 1.0f));
        scene.getComponent<MeshComponent>(holder.getEntity()).submeshes[0].material = decalUnlit(1.0f, 0.0f, 0.0f);

        int width = 0, height = 0;
        const std::vector<uint8_t> rgba = frame(width, height);
        ASSERT_EQ(rgba.size(), (size_t)width * height * 4);
        const double share = redShare(rgba, width, Vector3(0.0f, 0.0f, -distance), half);
        int bx = 0, by = 0;
        ASSERT_TRUE(project(Vector3(2.5f * half, 0.0f, -distance), bx, by));
        std::printf("[measured] %.0f m: %.4f of the decal's square red, %d triangles\n", distance, share, projector.getTriangles());
        EXPECT_GE(share, 0.999) << "the wall shows through the decal";
        EXPECT_TRUE(isGrey(rgba, width, bx, by)) << "the wall beside the box is not grey";
        EXPECT_GT(projector.getTriangles(), 0);
        EXPECT_EQ(scene.getSystem<RenderSystem>()->getSceneInputUsage() & 1u, 0u) << "a depth pre-pass ran";
        // (the wall and the holder go with their handles)
    }
    EXPECT_NO_ENGINE_ERRORS();
}

// AC4: moved along the wall, the decal follows; with nothing in its box it draws nothing; off, too
TEST_F(DecalProjectorGpu, FollowsTheProjectorAndCoversNothingOutsideItsBox){
    JASPER_REQUIRE_GPU();
    Primitive wall(&scene);
    wall.createBox(20.0f, 20.0f, 0.2f);
    wall.setPosition(0.0f, 0.0f, -5.1f);
    wall.setMaterial(decalUnlit(0.5f, 0.5f, 0.5f));
    GameObject holder(&scene);
    holder.setPosition(-1.0f, 0.0f, -5.0f);
    DecalProjector projector(&scene, holder.getEntity());
    scene.getComponent<MeshComponent>(holder.getEntity()).submeshes[0].material = decalUnlit(1.0f, 0.0f, 0.0f);

    int width = 0, height = 0, x = 0, y = 0, ox = 0, oy = 0;
    std::vector<uint8_t> rgba = frame(width, height);
    ASSERT_TRUE(project(Vector3(-1.0f, 0.0f, -5.0f), x, y));
    ASSERT_TRUE(project(Vector3(1.0f, 0.0f, -5.0f), ox, oy));
    EXPECT_TRUE(isRed(rgba, width, x, y)) << "no decal where the projector is";
    EXPECT_TRUE(isGrey(rgba, width, ox, oy));

    holder.setPosition(1.0f, 0.0f, -5.0f);
    rgba = frame(width, height);
    EXPECT_TRUE(isRed(rgba, width, ox, oy)) << "the decal did not follow the projector";
    EXPECT_TRUE(isGrey(rgba, width, x, y)) << "the decal stayed where it was";

    // in front of the wall, its box short of it: nothing
    holder.setPosition(1.0f, 0.0f, -3.0f);
    rgba = frame(width, height);
    EXPECT_TRUE(isGrey(rgba, width, ox, oy)) << "a box that holds no surface drew";
    EXPECT_EQ(projector.getTriangles(), 0);

    holder.setPosition(1.0f, 0.0f, -5.0f);
    projector.setEnabled(false);
    rgba = frame(width, height);
    EXPECT_TRUE(isGrey(rgba, width, ox, oy)) << "a disabled projector drew";
    EXPECT_NO_ENGINE_ERRORS();
}

}  // namespace DecalProjectorGpuTest_cpp
