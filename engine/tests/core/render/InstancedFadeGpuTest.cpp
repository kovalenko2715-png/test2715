// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// The Instanced Mesh's camera-bound instances and distance fade
// (docs/superpowers/specs/2026-11-04-render-correctness-design.md 6.7):
// - an opaque billboard on the main camera kept its first rotation: only transparent sorting and
//   camera-dependent particles rebuilt on a camera move (Doriax e3aa4e1b8);
// - Cylindrical Billboard was stored, shown and scripted but never drawn; under a non-uniform
//   scale its face turns toward the camera's side once scaled;
// - any horizontal eye move rebuilt a fading batch's lists and buffers; they are cut past a
//   margin the fade has already shrunk to nothing, so small moves rebuild nothing;
// - the near fade (Near Fade Start/End, a far level of detail's inner edge) shrinks and cuts the
//   instances inside it, and the fade cuts and shrinks under SSR too (its G-buffer has it).
// - an Instanced Mesh's own sort (particle.sort, set by code) holds whatever its alignment; a
//   batch whose blend commutes (additive, multiply, writing no depth) is not sorted by its Auto
//   sort, and is sorted again once its material blends with alpha;
// - a blended batch listed before its load said it blends was not sorted until the camera moved;
// - an Instanced Mesh on a Model keeps its instance layout when the model loads again (a
//   structural reload: prepareMeshForDataReload): its instances draw where and as they were, and no
//   pipeline leaves the instance inputs without a buffer.
// glcore and Vulkan.

#include "Engine.h"
#include "Scene.h"
#include "component/CameraComponent.h"
#include "component/InstancedMeshComponent.h"
#include "component/MeshComponent.h"
#include "object/Camera.h"
#include "object/Light.h"
#include "object/Model.h"
#include "object/Primitive.h"
#include "pool/ShaderPool.h"
#include "render/ObjectRender.h"
#include "subsystem/RenderSystem.h"
#include "texture/Material.h"

#include "GpuEnvironment.h"
#include "LogCapture.h"
#include "Readback.h"
#include "TempDir.h"

#include <gtest/gtest.h>

#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <fstream>
#include <string>
#include <vector>

namespace InstancedFadeGpuTest_cpp {

using namespace jasperengine;
using namespace jasperengine::test;

namespace {

    class InstancedFadeGpu : public ::testing::Test {
    protected:
        Scene scene;
        Camera camera{&scene};
        Light sun{&scene};
        Primitive batch{&scene};

        void SetUp() override{
            camera.setType(CameraType::CAMERA_PERSPECTIVE);
            camera.setPosition(0.0f, 2.0f, 6.0f);
            camera.setTarget(0.0f, 0.0f, 0.0f);
            camera.activate();
            sun.setType(LightType::DIRECTIONAL);
            sun.setDirection(0.0f, -1.0f, -0.3f);
            sun.setShadows(false);
            batch.createPlane(1.0f, 1.0f);
            batch.createInstancedMesh();
            Engine::setScene(&scene);
        }

        void TearDown() override{
            Engine::removeScene(&scene);
        }

        void settle(){
            Scene* current = &scene;
            EXPECT_TRUE(GpuEnvironment::runFrames([current](){
                return current->getSystem<RenderSystem>()->isAllLoaded();
            })) << "the scene never finished loading";
            GpuEnvironment::drawFrames(2);
        }

        // loaded, then a camera move: what sorts a blended batch whatever its load's timing
        // (its first instance build can come before its material says it blends)
        void settleAndMoveCamera(){
            settle();
            moves++;
            camera.setPosition(0.0f, 8.0f, 0.01f + 0.01f * (float)moves);
            GpuEnvironment::drawFrames(2);
        }
        int moves = 0;

        InstancedMeshComponent& instances(){
            return scene.getComponent<InstancedMeshComponent>(batch.getEntity());
        }

        // the main camera's rotation in the world (the batch's entity has none)
        Quaternion cameraRotation(){
            Quaternion rotation;
            rotation.fromRotationMatrix(scene.getComponent<CameraComponent>(camera.getEntity()).viewMatrix.inverse());
            return rotation;
        }

        // two unlit quads seen from straight above, over each other in the middle of the view:
        // a red one 1 m up (near the camera) and a green one on the ground, listed in that order
        // or the other way round; half their colour covers what is behind them
        static constexpr float NEAR_HEIGHT = 1.0f;
        void stackedQuads(MaterialBlendMode blend, bool nearFirst){
            scene.setBackgroundColor(0.0f, 0.0f, 0.0f, 1.0f);
            camera.setPosition(0.0f, 8.0f, 0.01f);
            camera.setTarget(0.0f, 0.0f, 0.0f);
            batch.setFaceCulling(false);
            setQuadBlend(blend);
            listQuads(nearFirst, true);
        }

        void setQuadBlend(MaterialBlendMode blend){
            Material material = batch.getMaterial();
            material.lighting = MaterialLighting::NONE;
            material.blendMode = blend;
            batch.setMaterial(material);
        }

        void listQuads(bool nearFirst, bool add){
            const Vector3 nearPosition(0.0f, NEAR_HEIGHT, 0.0f);
            const Vector3 farPosition(0.0f, 0.0f, 0.0f);
            const Vector4 red(1.0f, 0.0f, 0.0f, 0.5f);
            const Vector4 green(0.0f, 1.0f, 0.0f, 0.5f);
            const Vector3 size(2.0f, 1.0f, 2.0f);
            for (size_t i = 0; i < 2; i++){
                const bool nearQuad = (i == 0) == nearFirst;
                if (add)
                    batch.addInstance(nearQuad ? nearPosition : farPosition, Quaternion(), size, nearQuad ? red : green);
                else
                    batch.updateInstance(i, nearQuad ? nearPosition : farPosition, Quaternion(), size, nearQuad ? red : green);
            }
        }

        // a column of the first render instance's matrix (0 x, 1 y, 2 z), unit length
        Vector3 instanceAxis(int column){
            const Matrix4& m = instances().renderInstances.at(0).instanceMatrix;
            return Vector3(m[column][0], m[column][1], m[column][2]).normalized();
        }
    };

    // the pixels of the target the batch covers (anything brighter than the black background)
    int fadeCoveredPixels(){
        Framebuffer& target = GpuEnvironment::target();
        std::vector<uint8_t> rgba;
        readTexture(target.getRender().getColorTexture(), (int)target.getWidth(), (int)target.getHeight(), rgba);
        int covered = 0;
        for (size_t i = 0; i + 3 < rgba.size(); i += 4)
            covered += (rgba[i] + rgba[i + 1] + rgba[i + 2] > 30) ? 1 : 0;
        return covered;
    }

    // the whole target, RGBA8
    std::vector<uint8_t> readFadeTarget(){
        Framebuffer& target = GpuEnvironment::target();
        std::vector<uint8_t> rgba;
        readTexture(target.getRender().getColorTexture(), (int)target.getWidth(), (int)target.getHeight(), rgba);
        return rgba;
    }

    // the RGBA of the target's centre pixel
    std::vector<int> centrePixel(){
        Framebuffer& target = GpuEnvironment::target();
        const std::vector<uint8_t> rgba = readFadeTarget();
        const size_t at = ((size_t)(target.getHeight() / 2) * (size_t)target.getWidth() + (size_t)(target.getWidth() / 2)) * 4;
        if (rgba.size() < at + 4)
            return {0, 0, 0, 0};
        return {rgba[at], rgba[at + 1], rgba[at + 2], rgba[at + 3]};
    }

    // the height of a render instance (its translation's y; the batch has no transform)
    float renderInstanceHeight(const InstancedMeshComponent& instmesh, size_t index){
        return instmesh.renderInstances.at(index).instanceMatrix[3][1];
    }

    void expectAxisNear(const Vector3& actual, const Vector3& expected, const char* what){
        EXPECT_NEAR(actual.x, expected.x, 1e-3f) << what;
        EXPECT_NEAR(actual.y, expected.y, 1e-3f) << what;
        EXPECT_NEAR(actual.z, expected.z, 1e-3f) << what;
    }

}

TEST_F(InstancedFadeGpu, AnOpaqueBillboardFollowsTheCameraRotation){
    JASPER_REQUIRE_GPU();
    batch.addInstance(Vector3(0.0f, 0.0f, 0.0f));
    batch.setInstancedBillboard(true);
    settle();
    ASSERT_FALSE(instances().renderInstances.empty());
    expectAxisNear(instanceAxis(2), cameraRotation() * Vector3(0.0f, 0.0f, 1.0f), "the billboard does not face the camera");

    // the camera turns where it stands
    camera.setTarget(3.0f, 0.0f, 0.0f);
    GpuEnvironment::drawFrames(2);
    expectAxisNear(instanceAxis(2), cameraRotation() * Vector3(0.0f, 0.0f, 1.0f), "the opaque billboard kept its old rotation");
    EXPECT_NO_ENGINE_ERRORS();
}

TEST_F(InstancedFadeGpu, CylindricalBillboardTurnsAboutUpOnly){
    JASPER_REQUIRE_GPU();
    batch.addInstance(Vector3(0.0f, 0.0f, 0.0f));
    batch.setInstancedBillboard(true, true);
    camera.setPosition(4.0f, 4.0f, 0.0f);
    settle();
    ASSERT_FALSE(instances().renderInstances.empty());
    // upright, its face toward the camera's side
    expectAxisNear(instanceAxis(1), Vector3(0.0f, 1.0f, 0.0f), "the cylindrical billboard tilts");
    expectAxisNear(instanceAxis(2), Vector3(1.0f, 0.0f, 0.0f), "the cylindrical billboard does not face the camera's side");

    // straight above, looking down: no side to face, it keeps its yaw
    camera.setPosition(0.0f, 6.0f, 0.0f);
    camera.setTarget(0.0f, 0.0f, 0.0f);
    camera.setUp(0.0f, 0.0f, -1.0f);
    GpuEnvironment::drawFrames(2);
    expectAxisNear(instanceAxis(1), Vector3(0.0f, 1.0f, 0.0f), "the cylindrical billboard tilts under a camera above it");
    expectAxisNear(instanceAxis(2), Vector3(1.0f, 0.0f, 0.0f), "a camera straight above changed the yaw");
    EXPECT_NO_ENGINE_ERRORS();
}

TEST_F(InstancedFadeGpu, CylindricalBillboardFacesTheCameraUnderAScale){
    JASPER_REQUIRE_GPU();
    batch.addInstance(Vector3(0.0f, 0.0f, 0.0f));
    batch.setInstancedBillboard(true, true);
    const Vector3 scale(2.0f, 1.0f, 0.5f);
    batch.setScale(scale);
    camera.setPosition(4.0f, 4.0f, 4.0f);
    settle();
    ASSERT_FALSE(instances().renderInstances.empty());
    // the drawn face's normal: the cross of its scaled x and y axes
    const Matrix4& m = instances().renderInstances.at(0).instanceMatrix;
    const Vector3 x(m[0][0] * scale.x, m[0][1] * scale.y, m[0][2] * scale.z);
    const Vector3 y(m[1][0] * scale.x, m[1][1] * scale.y, m[1][2] * scale.z);
    expectAxisNear(x.crossProduct(y).normalized(), Vector3(1.0f, 0.0f, 1.0f).normalized(), "the scaled cylindrical billboard does not face the camera's side");
    EXPECT_NO_ENGINE_ERRORS();
}

TEST_F(InstancedFadeGpu, SubMarginMovesDoNotRebuild){
    JASPER_REQUIRE_GPU();
    for (int i = 0; i < 8; i++)
        batch.addInstance(Vector3((float)i * 3.0f, 0.0f, 0.0f));
    batch.setDistanceFade(true);
    batch.setFadeRange(10.0f, 20.0f);
    settle();
    const Vector3 cutEye = instances().lastFadeCullEye;
    // the margin: max(0.25, 0.04 * (20 - 10)) = 0.4
    EXPECT_NEAR(instances().lastCullSlack, 0.4f, 1e-5f);

    camera.setPosition(0.1f, 2.0f, 6.0f);
    GpuEnvironment::drawFrames(2);
    EXPECT_EQ(instances().lastFadeCullEye.x, cutEye.x) << "a move inside the margin rebuilt the lists";

    camera.setPosition(1.0f, 2.0f, 6.0f);
    GpuEnvironment::drawFrames(2);
    EXPECT_NE(instances().lastFadeCullEye.x, cutEye.x) << "a move past the margin did not cut the lists again";
    EXPECT_NO_ENGINE_ERRORS();
}

TEST_F(InstancedFadeGpu, NearFadeCutsTheInstancesInsideIt){
    JASPER_REQUIRE_GPU();
    // the eye at (0, 0) in the batch's space: 1 m and 12 m away
    camera.setPosition(0.0f, 2.0f, 0.01f);
    batch.addInstance(Vector3(1.0f, 0.0f, 0.0f));
    batch.addInstance(Vector3(12.0f, 0.0f, 0.0f));
    batch.setDistanceFade(true);
    batch.setFadeRange(30.0f, 40.0f);
    batch.setNearFadeRange(4.0f, 5.0f);
    settle();
    EXPECT_EQ(instances().numVisible, 1u) << "the instance inside the near fade is drawn";

    batch.setNearFadeRange(0.0f, 0.0f);
    GpuEnvironment::drawFrames(2);
    EXPECT_EQ(instances().numVisible, 2u) << "an empty near range still cuts";
    EXPECT_NO_ENGINE_ERRORS();
}

TEST_F(InstancedFadeGpu, TheFadeCutsAndShrinksUnderSsr){
    JASPER_REQUIRE_GPU();
    scene.setSSREnabled(true);
    camera.setPosition(0.0f, 2.0f, 0.01f);
    batch.addInstance(Vector3(1.0f, 0.0f, 0.0f));
    batch.addInstance(Vector3(25.0f, 0.0f, 0.0f));
    batch.setDistanceFade(true);
    batch.setFadeRange(10.0f, 20.0f);
    settle();
    EXPECT_EQ(instances().numVisible, 1u) << "SSR turned the distance cut off";
    const Submesh& submesh = scene.getComponent<MeshComponent>(batch.getEntity()).submeshes[0];
    ASSERT_TRUE(submesh.gbufferShader) << "SSR on draws no G-buffer";
    EXPECT_EQ(ShaderPool::getShaderPropertyName(ShaderType::GBUFFER, 18, true), "Ifd");
    EXPECT_NE(submesh.gbufferShaderProperties & (uint64_t(1) << 18), 0u) << "the G-buffer does not shrink faded instances ('Ifd')";
    EXPECT_NO_ENGINE_ERRORS();
}

// inside the near band an instance is drawn shrunk toward its base: half way through, at half size
TEST_F(InstancedFadeGpu, TheNearBandShrinksTheInstance){
    JASPER_REQUIRE_GPU();
    scene.setBackgroundColor(0.0f, 0.0f, 0.0f, 1.0f);
    scene.setGlobalIllumination(1.0f);
    camera.setPosition(0.0f, 8.0f, 0.01f);
    camera.setTarget(0.0f, 0.0f, 0.0f);
    batch.setFaceCulling(false);
    batch.addInstance(Vector3(3.0f, 0.0f, 0.0f));
    batch.setDistanceFade(true);
    batch.setFadeRange(30.0f, 40.0f);
    settle();
    const int whole = fadeCoveredPixels();
    ASSERT_GT(whole, 50) << "the instance does not draw";

    // the instance 3 m away, the band from 2 m to 4 m: half its size, a quarter of its area
    batch.setNearFadeRange(2.0f, 4.0f);
    GpuEnvironment::drawFrames(3);
    const int band = fadeCoveredPixels();
    EXPECT_GT(band, whole / 10) << "the instance half way through the band vanished";
    EXPECT_LT(band, whole / 2) << "the instance half way through the band is not shrunk";
    EXPECT_NO_ENGINE_ERRORS();
}

// particle.sort = Keep held only for an aligned (Particle System) batch: with alignment None the
// blended batch was sorted back to front anyway, and the red quad drew over the green one
TEST_F(InstancedFadeGpu, KeepSortHoldsTheListOrderWithoutAnAlignment){
    JASPER_REQUIRE_GPU();
    stackedQuads(MaterialBlendMode::ALPHA, true);
    instances().particle.sort = InstanceSortMode::Keep;
    settleAndMoveCamera();
    ASSERT_EQ(instances().particle.alignment, InstanceAlignment::None);
    ASSERT_EQ(instances().renderInstances.size(), 2u);
    EXPECT_FLOAT_EQ(renderInstanceHeight(instances(), 0), NEAR_HEIGHT) << "the Keep batch was sorted";
    // the far green quad, listed last, draws over the near red one
    const std::vector<int> pixel = centrePixel();
    EXPECT_GT(pixel[1], pixel[0]) << "the quads did not draw in their listed order";
    EXPECT_NO_ENGINE_ERRORS();
}

// an additive batch draws the same picture in any order: Auto leaves it as listed (no sort on a
// camera move), and both lists give the same frame
TEST_F(InstancedFadeGpu, AnAdditiveBatchIsNotSorted){
    JASPER_REQUIRE_GPU();
    stackedQuads(MaterialBlendMode::ADDITIVE, true);
    settleAndMoveCamera();
    EXPECT_TRUE(scene.getComponent<MeshComponent>(batch.getEntity()).orderFreeBlend);
    ASSERT_EQ(instances().renderInstances.size(), 2u);
    EXPECT_FLOAT_EQ(renderInstanceHeight(instances(), 0), NEAR_HEIGHT) << "a camera move sorted the additive batch";
    const std::vector<uint8_t> nearFirst = readFadeTarget();

    listQuads(false, false);
    GpuEnvironment::drawFrames(2);
    EXPECT_FLOAT_EQ(renderInstanceHeight(instances(), 0), 0.0f) << "the additive batch did not keep its new list";
    const std::vector<uint8_t> farFirst = readFadeTarget();
    ASSERT_EQ(nearFirst.size(), farFirst.size());
    ASSERT_FALSE(nearFirst.empty());
    int differing = 0;
    int lit = 0;
    for (size_t i = 0; i < nearFirst.size(); i++){
        differing += (std::abs((int)nearFirst[i] - (int)farFirst[i]) > 1) ? 1 : 0;
        lit += (nearFirst[i] > 30) ? 1 : 0;
    }
    EXPECT_GT(lit, 50) << "the quads do not draw";
    EXPECT_EQ(differing, 0) << "the additive frame depends on the instances' order";
    EXPECT_NO_ENGINE_ERRORS();
}

// an additive batch whose material turns to alpha at run time is sorted back to front again (the
// near red quad over the green one)
TEST_F(InstancedFadeGpu, AnAdditiveBatchTurnedAlphaIsSortedAgain){
    JASPER_REQUIRE_GPU();
    stackedQuads(MaterialBlendMode::ADDITIVE, true);
    settle();
    ASSERT_TRUE(scene.getComponent<MeshComponent>(batch.getEntity()).orderFreeBlend);

    setQuadBlend(MaterialBlendMode::ALPHA);
    settleAndMoveCamera();
    EXPECT_FALSE(scene.getComponent<MeshComponent>(batch.getEntity()).orderFreeBlend) << "the blend switch kept the order-free flag";
    ASSERT_EQ(instances().renderInstances.size(), 2u);
    EXPECT_FLOAT_EQ(renderInstanceHeight(instances(), 0), 0.0f) << "the batch turned alpha is not sorted";
    const std::vector<int> pixel = centrePixel();
    EXPECT_GT(pixel[0], pixel[1]) << "the near quad does not draw over the far one";
    EXPECT_NO_ENGINE_ERRORS();
}

// a blended batch is sorted by its load, with no camera move: it was listed before its load said
// it blends, and kept that order (the far quad over the near one) until the camera moved
TEST_F(InstancedFadeGpu, AnAlphaBatchIsSortedByItsLoad){
    JASPER_REQUIRE_GPU();
    stackedQuads(MaterialBlendMode::ALPHA, true);
    settle();
    ASSERT_EQ(instances().renderInstances.size(), 2u);
    EXPECT_FLOAT_EQ(renderInstanceHeight(instances(), 0), 0.0f) << "the loaded alpha batch keeps its list order";
    const std::vector<int> pixel = centrePixel();
    EXPECT_GT(pixel[0], pixel[1]) << "the near quad does not draw over the far one";
    EXPECT_NO_ENGINE_ERRORS();
}

namespace {

    // a 1 x 1 quad facing +z with UVs, normals and white vertex colours (COLOR_0), as a .gltf
    std::string writeColouredQuad(const TempDir& dir){
        const float positions[] = {-0.5f, -0.5f, 0.0f, 0.5f, -0.5f, 0.0f, 0.5f, 0.5f, 0.0f, -0.5f, 0.5f, 0.0f};
        const float normals[] = {0, 0, 1, 0, 0, 1, 0, 0, 1, 0, 0, 1};
        const float uvs[] = {0, 1, 1, 1, 1, 0, 0, 0};
        const float colours[] = {1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1};
        const uint16_t indices[] = {0, 1, 2, 0, 2, 3};
        {
            std::ofstream out(dir.file("quad.bin"), std::ios::binary);
            out.write(reinterpret_cast<const char*>(positions), sizeof(positions));
            out.write(reinterpret_cast<const char*>(normals), sizeof(normals));
            out.write(reinterpret_cast<const char*>(uvs), sizeof(uvs));
            out.write(reinterpret_cast<const char*>(colours), sizeof(colours));
            out.write(reinterpret_cast<const char*>(indices), sizeof(indices));
        }
        std::ofstream(dir.file("quad.gltf")) << R"({
"asset": {"version": "2.0"},
"scene": 0, "scenes": [{"nodes": [0]}], "nodes": [{"mesh": 0}],
"meshes": [{"primitives": [{"attributes": {"POSITION": 0, "NORMAL": 1, "TEXCOORD_0": 2, "COLOR_0": 3}, "indices": 4}]}],
"buffers": [{"uri": "quad.bin", "byteLength": 204}],
"bufferViews": [
  {"buffer": 0, "byteOffset": 0, "byteLength": 48},
  {"buffer": 0, "byteOffset": 48, "byteLength": 48},
  {"buffer": 0, "byteOffset": 96, "byteLength": 32},
  {"buffer": 0, "byteOffset": 128, "byteLength": 64},
  {"buffer": 0, "byteOffset": 192, "byteLength": 12}],
"accessors": [
  {"bufferView": 0, "componentType": 5126, "count": 4, "type": "VEC3", "min": [-0.5, -0.5, 0], "max": [0.5, 0.5, 0]},
  {"bufferView": 1, "componentType": 5126, "count": 4, "type": "VEC3"},
  {"bufferView": 2, "componentType": 5126, "count": 4, "type": "VEC2"},
  {"bufferView": 3, "componentType": 5126, "count": 4, "type": "VEC4"},
  {"bufferView": 4, "componentType": 5123, "count": 6, "type": "SCALAR"}]
})";
        return dir.file("quad.gltf").generic_string();
    }

    // the covered pixels of the target's left and right halves, and their summed red and green
    struct HalvesInk {
        int covered[2] = {0, 0};
        long red[2] = {0, 0};
        long green[2] = {0, 0};
    };

    HalvesInk halvesInk(){
        Framebuffer& target = GpuEnvironment::target();
        std::vector<uint8_t> rgba;
        readTexture(target.getRender().getColorTexture(), (int)target.getWidth(), (int)target.getHeight(), rgba);
        HalvesInk ink;
        const int width = (int)target.getWidth();
        for (size_t i = 0; i + 3 < rgba.size(); i += 4){
            if (rgba[i] + rgba[i + 1] + rgba[i + 2] <= 30)
                continue;
            const int half = ((int)((i / 4) % (size_t)width) < width / 2) ? 0 : 1;
            ink.covered[half]++;
            ink.red[half] += rgba[i];
            ink.green[half] += rgba[i + 1];
        }
        return ink;
    }

}

TEST(InstancedModelReloadGpu, AReloadKeepsTheInstanceLayout){
    JASPER_REQUIRE_GPU();
    TempDir dir;
    const std::string quad = writeColouredQuad(dir);

    Scene scene;
    Camera camera(&scene);
    camera.setType(CameraType::CAMERA_PERSPECTIVE);
    camera.setPosition(0.0f, 0.0f, 5.0f);
    camera.setTarget(0.0f, 0.0f, 0.0f);
    camera.activate();
    scene.setBackgroundColor(0.0f, 0.0f, 0.0f, 1.0f);
    scene.setGlobalIllumination(1.0f);
    Light sun(&scene);
    sun.setType(LightType::DIRECTIONAL);
    sun.setDirection(0.0f, 0.0f, -1.0f);
    sun.setShadows(false);
    Engine::setScene(&scene);
    struct SceneRemover {
        Scene* scene;
        ~SceneRemover(){ Engine::removeScene(scene); }
    } remover{&scene};
    auto settleScene = [&scene](){
        return GpuEnvironment::runFrames([&scene](){
            return scene.getSystem<RenderSystem>()->isAllLoaded();
        });
    };

    Model model(&scene);
    ASSERT_TRUE(model.loadModel(quad));
    model.setFaceCulling(false);
    // a red instance on the left, a green one on the right
    model.addInstance(Vector3(-1.2f, 0.0f, 0.0f), Quaternion(), Vector3(1.0f, 1.0f, 1.0f), Vector4(1.0f, 0.0f, 0.0f, 1.0f));
    model.addInstance(Vector3(1.2f, 0.0f, 0.0f), Quaternion(), Vector3(1.0f, 1.0f, 1.0f), Vector4(0.0f, 1.0f, 0.0f, 1.0f));
    ASSERT_TRUE(settleScene());
    const size_t layout = scene.getComponent<InstancedMeshComponent>(model.getEntity()).buffer.getAttributes().size();
    ASSERT_GT(layout, 0u);
    const HalvesInk before = halvesInk();
    ASSERT_GT(before.covered[0], 50) << "the left instance does not draw";
    ASSERT_GT(before.covered[1], 50) << "the right instance does not draw";

    // the model loads again: a structural reload (MeshSystem::loadGLTFModel ->
    // RenderSystem::prepareMeshForDataReload)
    const int unfed = ObjectRender::getUnfedVertexInputLoads();
    ASSERT_TRUE(model.loadModel(quad));
    ASSERT_TRUE(settleScene());

    EXPECT_EQ(ObjectRender::getUnfedVertexInputLoads(), unfed) << "a pipeline left the instance inputs without a buffer";
    const InstancedMeshComponent& instmesh = scene.getComponent<InstancedMeshComponent>(model.getEntity());
    EXPECT_EQ(instmesh.buffer.getAttributes().size(), layout) << "the instance layout is gone";
    EXPECT_EQ(instmesh.instances.size(), 2u);
    EXPECT_EQ(instmesh.numVisible, 2u);
    const HalvesInk after = halvesInk();
    for (int half = 0; half < 2; half++){
        SCOPED_TRACE(half == 0 ? "left (red) instance" : "right (green) instance");
        EXPECT_GT(after.covered[half], before.covered[half] * 9 / 10) << "it is no longer drawn where it was";
        EXPECT_LT(after.covered[half], before.covered[half] * 11 / 10 + 1);
    }
    EXPECT_GT(after.red[0], after.green[0]) << "the left instance lost its colour";
    EXPECT_GT(after.green[1], after.red[1]) << "the right instance lost its colour";
}

}  // namespace InstancedFadeGpuTest_cpp
