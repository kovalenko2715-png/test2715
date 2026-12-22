// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// GPU Instancing (spec S55 R1, AC1): a scene of many copies of a few meshes and materials, lit
// by a shadowing sun, with overlapping transparent planes in front, drawn with the project's GPU
// Instancing off (every draw alone: the submission before S55) and on (state sorted, batched).
// The two images are the same pixel for pixel, the transparent queue keeping its order (DrawSort
// covers the grouping), and on draws instanced batches. The existing core goldens, drawn with
// GPU Instancing on (the default), still match the images written before it.

#include "Engine.h"
#include "Scene.h"
#include "object/Camera.h"
#include "object/Light.h"
#include "object/Model.h"
#include "object/Primitive.h"
#include "pool/ShaderPool.h"
#include "render/LightingTiers.h"
#include "render/SSAOFrameStats.h"
#include "render/SystemRender.h"
#include "subsystem/RenderSystem.h"
#include "render/shadow/ShadowTypes.h"
#include "registry/EntityCloner.h"
#include "component/MeshComponent.h"

#include "GpuEnvironment.h"
#include "ImageCompare.h"
#include "LogCapture.h"
#include "Readback.h"
#include "TestPaths.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstdio>
#include <cstring>
#include <string>
#include <memory>
#include <functional>
#include <vector>

namespace InstancingGoldenTest_cpp {

using namespace jasperengine;
using namespace jasperengine::test;

namespace {

    class InstancingGoldenGpu : public ::testing::Test {
    protected:
        Scene scene;
        Camera camera{&scene};
        Light sun{&scene};
        std::vector<std::unique_ptr<Primitive>> objects;
        std::vector<std::unique_ptr<Model>> models;

        void SetUp() override{
            scene.setBackgroundColor(0.12f, 0.12f, 0.16f, 1.0f);
            camera.setType(CameraType::CAMERA_PERSPECTIVE);
            camera.setPosition(0.0f, 7.0f, 11.0f);
            camera.setTarget(0.0f, 0.0f, 0.0f);
            camera.activate();
            sun.setType(LightType::DIRECTIONAL);
            sun.setDirection(-0.4f, -1.0f, -0.5f);
            sun.setIntensity(1.5f);
            sun.setShadows(true);
            Engine::setScene(&scene);
        }

        void TearDown() override{
            objects.clear();
            models.clear();
            Engine::removeScene(&scene);
            Engine::setGpuInstancingEnabled(true);
            RenderSystem::setInstanceFastPathEnabled(true);
            RenderSystem::setInstanceFastPathVerifying(false);
            LightingTiers::setLightMode(LightMode::AUTOMATIC);
            Engine::setFixedDeltatime(0.0);
        }

        Primitive& add(){
            objects.push_back(std::make_unique<Primitive>(&scene));
            return *objects.back();
        }

        // the instance fast path's scene (#104): rows x columns spheres of one material over the
        // fixture's grid (2,000 by default), spread over the same square
        std::vector<Primitive*> addSpheres(int rows = 40, int columns = 50){
            std::vector<Primitive*> balls;
            const float dx = 13.0f / (float)columns;
            const float dz = 12.8f / (float)rows;
            for (int z = 0; z < rows; z++){
                for (int x = 0; x < columns; x++){
                    Primitive& ball = add();
                    ball.createSphere(0.1f, 12, 8);
                    ball.setColor(0.3f, 0.8f, 0.4f);
                    ball.setPosition(-6.5f + dx * (float)x, 2.5f + 0.05f * (float)(x % 3), -6.5f + dz * (float)z);
                    balls.push_back(&ball);
                }
            }
            return balls;
        }

        // a frame with the fast path off, then on, then in its verify mode: the same pixels, batches
        // and draws, and every repeat the verify mode predicts joins its batch. With a nudge, each
        // mode's last frame puts the casters back where the frame before had moved them from: the
        // shadow maps, cached while nothing moves, are drawn again in that frame
        void compareFastPath(const std::string& when, uint32_t minAppended, const std::function<void(bool)>& nudge = {}){
            RenderSystem::setInstanceFastPathEnabled(false);
            // A mesh still waiting for its batch variant draws alone. Changing the fast path
            // switches how the same programs draw, so settle them once for the three modes.
            const auto settled = [this](){
                if (!Engine::areScenesLoaded(false))
                    return false;
                if (scene.isSSAOEnabled()){
                    const auto ao = scene.getSystem<RenderSystem>()->getViewSSAOStats(SystemRender::FRAME_STATS_FRAME);
                    if (!ao.active || !ao.receivers || std::strcmp(ao.effective, "cortao") != 0)
                        return false;
                }
                auto meshes = scene.getComponentArray<MeshComponent>();
                for (size_t i = 0; i < meshes->size(); i++){
                    const MeshComponent& mesh = meshes->getComponentFromIndex(i);
                    if (mesh.needReload || mesh.needVariantReload)
                        return false;
                }
                return true;
            };
            ASSERT_TRUE(GpuEnvironment::runFrames(settled)) << when << ": the meshes never settled on their variants";
            auto frames = [&](){
                if (!settled() && !GpuEnvironment::runFrames(settled))
                    return false;
                if (nudge){
                    nudge(true);
                    GpuEnvironment::drawFrames(1);
                    nudge(false);
                }
                GpuEnvironment::drawFrames(1);
                return true;
            };
            ASSERT_TRUE(frames());
            const std::vector<uint8_t> full = readInstancingTarget();
            const DrawBatchStats fullStats = SystemRender::getDrawBatchStats();
            const RenderStats fullFrame = SystemRender::getRenderStats(SystemRender::FRAME_STATS_FRAME);
            const uint32_t fullDraws = frameDraws();
            auto receivers = [this](){
                return scene.getSystem<RenderSystem>()->getViewSSAOStats(SystemRender::FRAME_STATS_FRAME).receivers;
            };
            const uint32_t fullReceivers = receivers();
            if (scene.isSSAOEnabled()){
                EXPECT_GE(fullReceivers, minAppended);
            }

            RenderSystem::setInstanceFastPathEnabled(true);
            ASSERT_TRUE(frames());
            const std::vector<uint8_t> fast = readInstancingTarget();
            const DrawBatchStats fastStats = SystemRender::getDrawBatchStats();
            const RenderStats fastFrame = SystemRender::getRenderStats(SystemRender::FRAME_STATS_FRAME);
            const uint32_t fastDraws = frameDraws();
            EXPECT_EQ(receivers(), fullReceivers) << when;

            RenderSystem::setInstanceFastPathVerifying(true);
            ASSERT_TRUE(frames());
            const DrawBatchStats verifyStats = SystemRender::getDrawBatchStats();
            EXPECT_EQ(receivers(), fullReceivers) << when;
            RenderSystem::setInstanceFastPathVerifying(false);
            const PassCounts shadow = passCounts("shadow");
            std::printf("[instancing] %s, fast path: %u of %u batched instances appended; %u instanced draws (full path %u); "
                        "verify: %u predicted, %u mispredicted; shadow passes: %u draws, %u instances\n", when.c_str(),
                        fastStats.appendedInstances, fastStats.batchedInstances, fastStats.instancedDraws, fullStats.instancedDraws,
                        verifyStats.predictedRepeats, verifyStats.mispredictedRepeats, shadow.draws, shadow.instances);

            EXPECT_EQ(fullStats.appendedInstances, 0u) << when << ": the full path appends nothing";
            EXPECT_GE(fastStats.appendedInstances, minAppended) << when << ": the repeats took the fast path";
            EXPECT_EQ(fastStats.instancedDraws, fullStats.instancedDraws) << when;
            EXPECT_EQ(fastStats.batchedInstances, fullStats.batchedInstances) << when;
            // the draws of the frame's passes (RenderStats::drawCalls also counts what a frame does
            // outside them: it differed by thousands between equal frames, in the frame a pipeline is made)
            EXPECT_EQ(fastDraws, fullDraws) << when;
            EXPECT_EQ(fastFrame.triangles, fullFrame.triangles) << when;
            EXPECT_EQ(verifyStats.appendedInstances, 0u) << when << ": the verify mode draws every repeat the full way";
            EXPECT_GE(verifyStats.predictedRepeats, minAppended) << when;
            EXPECT_EQ(verifyStats.mispredictedRepeats, 0u) << when << ": a draw the fast path takes for a repeat does not join its batch";
            ASSERT_EQ(fast.size(), full.size());
            if (differentPixels(fast, full) > 0){
                const int width = (int)GpuEnvironment::target().getWidth();
                const int height = (int)GpuEnvironment::target().getHeight();
                writePng(getOutputDirectory() + "/fast_path_off_" + when + ".png", full, width, height);
                writePng(getOutputDirectory() + "/fast_path_on_" + when + ".png", fast, width, height);
            }
            expectSameFrame(full, fast, ("pixels that differ with the instance fast path, " + when).c_str());
        }

        // a 6 x 6 grid of glTF boxes and spheres (one vertex buffer per file, shared by its Models:
        // the meshes GPU Instancing batches) in two colours, a floor (too small to be instanced:
        // dynamic batching's), and three overlapping transparent planes nearer the camera
        void buildScene(){
            Primitive& floor = add();
            floor.createPlane(14.0f, 14.0f);
            floor.setColor(0.7f, 0.7f, 0.65f);
            for (int z = 0; z < 6; z++){
                for (int x = 0; x < 6; x++){
                    models.push_back(std::make_unique<Model>(&scene));
                    Model& model = *models.back();
                    const bool sphere = (x + z) % 3 == 2;
                    EXPECT_TRUE(model.loadModel(sphere ? "gltf/instancing/sphere.gltf" : "gltf/instancing/box.gltf"));
                    if (sphere)
                        model.setColor(0.9f, 0.5f, 0.2f);
                    else if ((x + z) % 2 == 0)
                        model.setColor(0.2f, 0.6f, 0.9f);
                    else
                        model.setColor(0.8f, 0.2f, 0.3f);
                    model.setPosition(-5.0f + 2.0f * (float)x, 0.5f, -5.0f + 2.0f * (float)z);
                    model.setRotation(0.0f, 15.0f * (float)(x + z), 0.0f);
                }
            }
            const float colors[3][4] = {{1.0f, 0.2f, 0.2f, 0.5f}, {0.2f, 1.0f, 0.2f, 0.5f}, {0.2f, 0.2f, 1.0f, 0.5f}};
            for (int i = 0; i < 3; i++){
                Primitive& glass = add();
                glass.createPlane(2.5f, 2.5f);
                glass.setColor(colors[i][0], colors[i][1], colors[i][2], colors[i][3]);
                glass.setTransparent(true);
                glass.setRotation(70.0f, 0.0f, 0.0f);
                glass.setPosition(-1.0f + 0.9f * (float)i, 2.0f, 4.0f + 0.4f * (float)i);
            }
        }

        bool render(){
            Scene* current = &scene;
            return GpuEnvironment::runFrames([current](){
                return current->getSystem<RenderSystem>()->isAllLoaded();
            });
        }

        // render(), then the frames until a pass of that label runs: SSAO's full-screen shaders build
        // in the background, and its depth pre-pass starts with them, not with the meshes
        bool renderWithPass(const char* label){
            if (!render())
                return false;
            return GpuEnvironment::runFrames([label](){ return passCounts(label).found; });
        }

        // the draws of the last frame's passes, every pass
        static uint32_t frameDraws(){
            uint32_t draws = 0;
            for (const PassRecord& pass : SystemRender::getPassList(SystemRender::FRAME_STATS_FRAME, false).passes){
                if (pass.executed)
                    draws += pass.draws;
            }
            return draws;
        }

        // the frame's passes of a label (prefix "shadow": the shadow atlas, its static layer and
        // the point atlas), their draws and instances
        struct PassCounts { uint32_t draws = 0; uint32_t instances = 0; uint32_t viewTag = 0; bool found = false; };
        static PassCounts passCounts(const char* label){
            PassCounts counts;
            const PassList list = SystemRender::getPassList(SystemRender::FRAME_STATS_FRAME, false);
            for (const PassRecord& pass : list.passes){
                if (!pass.executed || std::strcmp(pass.label, label) != 0)
                    continue;
                counts.draws += pass.draws;
                counts.instances += pass.instances;
                counts.viewTag = pass.viewTag;
                counts.found = true;
            }
            return counts;
        }

        // an attachment of the frame's first pass of that label (the Frame Debugger's preview):
        // attachment 0..3 colour, 4 depth (shown as depth); empty when it never came. On Vulkan the
        // preview's first capture comes back black while its pipeline is being made, ready all the
        // same: a capture counts once it holds something, and these passes all draw or clear above 0
        static std::vector<uint8_t> passImage(const char* label, int attachment){
            std::vector<uint8_t> rgba;
            for (int attempt = 0; attempt < 120; attempt++){
                rgba = capturePassImage(label, attachment);
                for (size_t i = 0; i < rgba.size(); i += 4){
                    if (rgba[i] != 0 || rgba[i + 1] != 0 || rgba[i + 2] != 0)
                        return rgba;
                }
                GpuEnvironment::drawFrames(1);
            }
            return rgba;
        }

        static std::vector<uint8_t> capturePassImage(const char* label, int attachment){
            const PassCounts counts = passCounts(label);
            PassPreviewRequest request;
            request.viewTag = counts.viewTag;
            request.label = label;
            request.attachment = attachment;
            request.mode = attachment == 4 ? 2 : 0;
            request.maxSize = 512;
            const uint64_t serial = SystemRender::getPassPreview().serial;
            SystemRender::requestPassPreview(request);
            std::vector<uint8_t> rgba;
            for (int frame = 0; frame < 30; frame++){
                GpuEnvironment::drawFrames(1);
                const PassPreviewResult result = SystemRender::getPassPreview();
                if (result.serial == serial)
                    continue;
                EXPECT_TRUE(result.ready) << label << ": " << result.reason;
                if (result.ready && SystemRender::getPassPreviewTexture())
                    readTexture(*SystemRender::getPassPreviewTexture(), result.width, result.height, rgba);
                break;
            }
            SystemRender::cancelPassPreview();
            return rgba;
        }

        static size_t differentPixels(const std::vector<uint8_t>& a, const std::vector<uint8_t>& b){
            if (a.size() != b.size())
                return a.size() + b.size();
            size_t different = 0;
            for (size_t i = 0; i < a.size(); i += 4){
                if (std::memcmp(&a[i], &b[i], 3) != 0)
                    different++;
            }
            return different;
        }

        static bool batchLinked(const Submesh& submesh){
            return submesh.batch && submesh.batch->render.isBatchVariant();
        }

        // The frames compare exactly, except on Metal. There a batch variant, which reads the draw's
        // matrices (bit for bit: packInstance) as vertex attributes, and its base, which reads them
        // from a uniform block, shade a few isolated pixels of the spheres' shadowed sides
        // differently: on an M4 Max 54-67 pixels, at most 9/255. The positions match (the shadow
        // atlas and the depth pre-pass compare exactly everywhere), and neither Metal's fast math
        // nor SPIRV-Cross's contraction is the cause (with invariant_float_math on every stage and
        // fast math off they stay). So on Metal a frame may differ in at most 1 pixel in 1000, by
        // at most 16/255: the instance normals transposed differ in 31,845 pixels, by up to 85/255.
        static void expectSameFrame(const std::vector<uint8_t>& a, const std::vector<uint8_t>& b, const char* what){
            ASSERT_EQ(a.size(), b.size()) << what;
            size_t different = 0;
            int largest = 0;
            for (size_t i = 0; i < a.size(); i += 4){
                int pixel = 0;
                for (size_t c = 0; c < 3; c++)
                    pixel = std::max(pixel, std::abs((int)a[i + c] - (int)b[i + c]));
                different += pixel > 0 ? 1 : 0;
                largest = std::max(largest, pixel);
            }
            std::printf("[instancing] %s: %zu pixels differ, by at most %d/255\n", what, different, largest);
#if defined(SOKOL_METAL)
            EXPECT_LE(different, a.size() / 4 / 1000) << what;
            EXPECT_LE(largest, 16) << what;
#else
            EXPECT_EQ(different, 0u) << what;
#endif
        }

        static std::vector<uint8_t> readInstancingTarget(){
            Framebuffer& target = GpuEnvironment::target();
            std::vector<uint8_t> rgba;
            readTexture(target.getRender().getColorTexture(), (int)target.getWidth(), (int)target.getHeight(), rgba);
            return rgba;
        }
    };

}

TEST_F(InstancingGoldenGpu, BatchedFrameMatchesUnbatched){
    JASPER_REQUIRE_GPU();
    buildScene();

    Engine::setGpuInstancingEnabled(false);
    ASSERT_TRUE(render()) << "the scene never finished loading";
    const std::vector<uint8_t> unbatched = readInstancingTarget();
    EXPECT_EQ(SystemRender::getDrawBatchStats().instancedDraws, 0u);

    // the meshes load again with their batch variants
    Engine::setGpuInstancingEnabled(true);
    ASSERT_TRUE(render()) << "the batch variants never finished loading";
    const std::vector<uint8_t> batched = readInstancingTarget();
    const DrawBatchStats stats = SystemRender::getDrawBatchStats();
    std::printf("[instancing] %u instanced draws for %u draws, %llu uniform bytes kept; %u offered, split by pipeline %u, "
                "elements %u, bindings %u (parts %x), uniforms %u (slots %x)\n", stats.instancedDraws, stats.batchedInstances,
                (unsigned long long)stats.uniformBytesKept, stats.offeredDraws, stats.splitPipeline, stats.splitElements,
                stats.splitBindings, stats.splitBindingParts, stats.splitUniforms, stats.splitUniformSlots);
    // what the first box loaded (a test that does not batch says why)
    const Submesh& first = scene.getComponent<MeshComponent>(models[0]->getEntity()).submeshes[0];
    ASSERT_TRUE(first.batch) << "the box holds no batch variants";
    const SubmeshBatchVariants& variants = *first.batch;
    std::printf("[instancing] box: batch shader %s (properties %llx), colour variant %s (%s), depth variant %s (%s)\n",
                variants.shader ? (variants.shader->isCreated() ? "built" : "not built") : "none",
                (unsigned long long)variants.shaderProperties, variants.render.isBatchVariant() ? "linked" : "not linked",
                variants.render.getBatchLinkFailure() ? variants.render.getBatchLinkFailure() : "-",
                variants.depthRender.isBatchVariant() ? "linked" : "not linked",
                variants.depthRender.getBatchLinkFailure() ? variants.depthRender.getBatchLinkFailure() : "-");
    EXPECT_GT(stats.instancedDraws, 0u);
    // the 36 grid objects in the colour pass alone
    EXPECT_GE(stats.batchedInstances, 30u);

    ASSERT_EQ(batched.size(), unbatched.size());
    if (differentPixels(batched, unbatched) > 0){
        const int width = (int)GpuEnvironment::target().getWidth();
        const int height = (int)GpuEnvironment::target().getHeight();
        writePng(getOutputDirectory() + "/instancing_off.png", unbatched, width, height);
        writePng(getOutputDirectory() + "/instancing_on.png", batched, width, height);
    }
    expectSameFrame(unbatched, batched, "pixels that differ with GPU Instancing on");
    EXPECT_NO_ENGINE_ERRORS();
}

// docs/specs/instance-fast-path.md (#104): with the fast path a repeat of the previous opaque draw
// becomes one more instance of its batch without a draw of its own; the frame, the instanced draws and
// the instances are the full path's, still and after every copy moved. 2,000 spheres of one material
// (built-in Lit, the shadowing sun) and the fixture's grid of glTF boxes and spheres in three colours
TEST_F(InstancingGoldenGpu, FastPathFrameMatchesTheFullPath){
    JASPER_REQUIRE_GPU();
    buildScene();
    std::vector<Primitive*> balls = addSpheres();
    compareFastPath("still", 1500);
    for (size_t i = 0; i < balls.size(); i++)
        balls[i]->setPosition(balls[i]->getPosition() + Vector3(0.05f, 0.3f * (float)(i % 5) / 5.0f, -0.04f));
    compareFastPath("moved", 1500);
    EXPECT_NO_ENGINE_ERRORS();
}

TEST_F(InstancingGoldenGpu, CortaoReceiversDoNotDependOnInstanceBatching){
    JASPER_REQUIRE_GPU();
    sun.setShadows(false);
    scene.setSSAOEnabled(true);
    scene.setSSAOMethod(SSAOMethod::CORTAO);
    addSpheres(6, 8);
    compareFastPath("CORTAO", 20);
    EXPECT_NO_ENGINE_ERRORS();
}

// the least the redrawn frame appends with the shadow fast path, over 600 spheres: above what the
// colour pass's repeats alone append, so the casters' depth draws took the fast path too (llvmpipe
// measured 3745 with the sun, the spot and the point light, and with static casters; 462 with the
// shadow loop's fast path off)
constexpr uint32_t MIN_LIGHTS = 3000;
constexpr uint32_t MIN_STATIC = 3000;

// the shadow passes' repeats (the casters' depth draws): the lit frame, which samples every shadow
// map, is the full path's under a directional light (its cascades), a spot light and a point light (its
// faces) at once, and over static casters (the cached static layer), each in a frame that draws its
// maps again. 600 spheres: runs of repeats in every cascade, face and slot. (The colour pass's
// repeats, still, are FastPathFrameMatchesTheFullPath's; a map kept from its cache draws no caster.)
TEST_F(InstancingGoldenGpu, FastPathShadowsMatchTheFullPath){
    JASPER_REQUIRE_GPU();
    buildScene();
    std::vector<Primitive*> balls = addSpheres(20, 30);
    // the casters move in the frame before the compared one and back in it (as the coins of #104
    // move every frame): its shadow maps are drawn again, with their depth repeats
    auto nudge = [&](bool away){
        const Vector3 step = away ? Vector3(0.03f, 0.0f, -0.02f) : Vector3(-0.03f, 0.0f, 0.02f);
        for (Primitive* ball : balls)
            ball->setPosition(ball->getPosition() + step);
    };
    // beside the sun: a spot light and a point light, shadowed (one set of variants to build)
    Light spot(&scene);
    spot.setType(LightType::SPOT);
    spot.setPosition(-3.0f, 7.0f, 2.0f);
    spot.setDirection(0.3f, -1.0f, -0.2f);
    spot.setConeAngle(50.0f, 70.0f);
    spot.setRange(30.0f);
    spot.setIntensity(60.0f);
    spot.setShadows(true);
    Light point(&scene);
    point.setType(LightType::POINT);
    point.setPosition(3.0f, 6.0f, 1.0f);
    point.setRange(30.0f);
    point.setIntensity(60.0f);
    point.setShadows(true);
    compareFastPath("lights_moving", MIN_LIGHTS, nudge);
    // static casters (the cached static layer, drawn again when they move)
    for (Primitive* ball : balls)
        scene.getComponent<MeshComponent>(ball->getEntity()).staticShadowCaster = true;
    compareFastPath("static_moving", MIN_STATIC, nudge);
    EXPECT_NO_ENGINE_ERRORS();
}

// #361, #370: transparent copies of a small glTF mesh (a model's own buffers: dynamic batching
// cannot take it) next to each other in the sorted transparent queue draw instanced, in their
// order: the frame is the one GPU Instancing off draws
TEST_F(InstancingGoldenGpu, TransparentNeighboursInstanceInOrder){
    JASPER_REQUIRE_GPU();
    Primitive& floor = add();
    floor.createPlane(14.0f, 14.0f);
    floor.setColor(0.7f, 0.7f, 0.65f);
    for (int i = 0; i < 8; i++){
        models.push_back(std::make_unique<Model>(&scene));
        Model& patch = *models.back();
        ASSERT_TRUE(patch.loadModel("gltf/plain.gltf"));
        patch.setColor(0.2f, 0.6f, 0.9f, 0.5f);
        patch.setTransparent(true);
        patch.setScale(1.6f);
        // overlapping: a wrong order would show
        patch.setPosition(-4.0f + 0.9f * (float)i, 0.3f, 2.0f + 0.25f * (float)i);
    }

    Engine::setGpuInstancingEnabled(false);
    ASSERT_TRUE(render()) << "the scene never finished loading";
    const std::vector<uint8_t> unbatched = readInstancingTarget();
    EXPECT_EQ(SystemRender::getDrawBatchStats().instancedDraws, 0u);

    Engine::setGpuInstancingEnabled(true);
    ASSERT_TRUE(render()) << "the batch variants never finished loading";
    const std::vector<uint8_t> batched = readInstancingTarget();
    const DrawBatchStats stats = SystemRender::getDrawBatchStats();
    EXPECT_GT(stats.instancedDraws, 0u) << "the transparent patches drew one by one";
    EXPECT_GE(stats.batchedInstances, 8u);
    ASSERT_EQ(batched.size(), unbatched.size());
    expectSameFrame(unbatched, batched, "pixels that differ with GPU Instancing on");
    EXPECT_NO_ENGINE_ERRORS();
}

// A runtime clone of an instanced mesh holds none of the original's batch variants (their
// pipelines and shaders, which the clone's load and destroy let go of): it loads its own, and
// once it is destroyed the original still draws instanced, and the frame is the one before the
// clone (an early version of this test saw 421 pixels differ; see the spec's Follow-ups)
TEST_F(InstancingGoldenGpu, CloneOfAnInstancedMeshLeavesTheOriginalsBatches){
    JASPER_REQUIRE_GPU();
    buildScene();
    ASSERT_TRUE(render()) << "the scene never finished loading";
    const std::vector<uint8_t> before = readInstancingTarget();
    const Entity original = models[0]->getEntity();
    ASSERT_TRUE(batchLinked(scene.getComponent<MeshComponent>(original).submeshes[0]));

    const std::vector<Entity> copies = EntityCloner::clone(&scene, EntityCloner::collectHierarchy(&scene, original), &scene);
    ASSERT_FALSE(copies.empty());
    const Submesh& copied = scene.getComponent<MeshComponent>(copies[0]).submeshes[0];
    EXPECT_FALSE(copied.batch) << "the clone holds the original's batch variants";

    ASSERT_TRUE(render()) << "the clone never finished loading";
    EXPECT_TRUE(batchLinked(scene.getComponent<MeshComponent>(copies[0]).submeshes[0]));
    EXPECT_NE(scene.getComponent<MeshComponent>(copies[0]).submeshes[0].batch,
              scene.getComponent<MeshComponent>(original).submeshes[0].batch);
    for (auto copy = copies.rbegin(); copy != copies.rend(); ++copy)
        scene.destroyEntity(*copy);
    ASSERT_TRUE(render());
    GpuEnvironment::drawFrames(2);

    EXPECT_TRUE(batchLinked(scene.getComponent<MeshComponent>(original).submeshes[0]));
    EXPECT_GT(SystemRender::getDrawBatchStats().instancedDraws, 0u);
    const std::vector<uint8_t> after = readInstancingTarget();
    const size_t different = differentPixels(before, after);
    if (different > 0){
        const int width = (int)GpuEnvironment::target().getWidth();
        const int height = (int)GpuEnvironment::target().getHeight();
        writePng(getOutputDirectory() + "/instancing_before_clone.png", before, width, height);
        writePng(getOutputDirectory() + "/instancing_after_clone.png", after, width, height);
    }
    EXPECT_EQ(different, 0u) << "pixels that differ once the clone is gone";
    EXPECT_NO_ENGINE_ERRORS();
}

// A cached shadow slot is the image a redraw makes: a caster whose detail levels arrive after its first
// shadow draw is drawn by its levels from then on, and the slot drawn at full detail is dirty (a fast
// machine drew the shadows before the spheres' levels were built and kept them: the sphere shadows' edges
// moved by a texel at the next invalidation, CloneOfAnInstancedMeshLeavesTheOriginalsBatches's 421 pixels)
TEST_F(InstancingGoldenGpu, CachedShadowsAreTheImageARedrawMakes){
    JASPER_REQUIRE_GPU();
    buildScene();
    ASSERT_TRUE(render()) << "the scene never finished loading";
    const std::vector<uint8_t> cached = readInstancingTarget();
    RenderSystem& system = *scene.getSystem<RenderSystem>();
    RenderSystem::ShadowDebugSettings debug = system.getShadowDebug();
    debug.forceRerender = true;
    system.setShadowDebug(debug);
    GpuEnvironment::drawFrames(2);
    EXPECT_GT(system.getShadowStats().passes, 0u) << "the comparison needs a fresh shadow map";
    debug.forceRerender = false;
    system.setShadowDebug(debug);
    GpuEnvironment::drawFrames(2);
    EXPECT_EQ(differentPixels(cached, readInstancingTarget()), 0u) << "pixels the redrawn shadow slots changed";
    EXPECT_NO_ENGINE_ERRORS();
}

// The batch variants (two render objects, 1.7 KB a submesh) are held only while GPU Instancing
// is on: off, no submesh holds any and the arrays' heap bytes drop by them; on again, they are
// made again and the frame is the one before
TEST_F(InstancingGoldenGpu, BatchVariantsHeldOnlyWhileInstancing){
    JASPER_REQUIRE_GPU();
    buildScene();
    ASSERT_TRUE(render()) << "the scene never finished loading";
    const std::vector<uint8_t> on = readInstancingTarget();
    auto heldAndBytes = [this](size_t& bytes){
        size_t held = 0;
        bytes = 0;
        for (std::unique_ptr<Model>& model : models){
            const MeshComponent& mesh = scene.getComponent<MeshComponent>(model->getEntity());
            bytes += mesh.arrayHeapBytes();
            for (unsigned int s = 0; s < mesh.numSubmeshes; s++)
                held += mesh.submeshes[s].batch ? 1 : 0;
        }
        return held;
    };
    size_t bytesOn = 0;
    EXPECT_EQ(heldAndBytes(bytesOn), models.size()) << "a grid object without batch variants while GPU Instancing is on";
    for (std::unique_ptr<Model>& model : models)
        EXPECT_TRUE(batchLinked(scene.getComponent<MeshComponent>(model->getEntity()).submeshes[0]));

    Engine::setGpuInstancingEnabled(false);
    ASSERT_TRUE(render()) << "the meshes never loaded again without GPU Instancing";
    size_t bytesOff = 0;
    EXPECT_EQ(heldAndBytes(bytesOff), 0u) << "batch variants held with GPU Instancing off";
    std::printf("[instancing] the grid's mesh arrays: %zu bytes with GPU Instancing on, %zu off (%zu a submesh)\n",
                bytesOn, bytesOff, (bytesOn - std::min(bytesOn, bytesOff)) / models.size());
    EXPECT_EQ(bytesOn - bytesOff, models.size() * sizeof(SubmeshBatchVariants));
    for (std::unique_ptr<Primitive>& object : objects)
        EXPECT_FALSE(scene.getComponent<MeshComponent>(object->getEntity()).submeshes[0].batch);
    EXPECT_EQ(SystemRender::getDrawBatchStats().instancedDraws, 0u);

    Engine::setGpuInstancingEnabled(true);
    ASSERT_TRUE(render()) << "the batch variants never loaded again";
    size_t bytesAgain = 0;
    EXPECT_EQ(heldAndBytes(bytesAgain), models.size());
    EXPECT_GT(SystemRender::getDrawBatchStats().instancedDraws, 0u);
    EXPECT_EQ(differentPixels(on, readInstancingTarget()), 0u) << "pixels that differ after GPU Instancing went off and on";
    EXPECT_NO_ENGINE_ERRORS();
}

// The batch variants belong to their last holder: game code keeping a copy of a loaded component
// (MeshComponent proto = ...) holds the ones it copied, the live mesh makes its own at its next
// load, and when the copy goes its variants' pipelines and pool shaders go with it
TEST_F(InstancingGoldenGpu, BatchVariantsFreedByTheirLastHolder){
    JASPER_REQUIRE_GPU();
    // one box: no other mesh holds its batch shaders
    models.push_back(std::make_unique<Model>(&scene));
    ASSERT_TRUE(models[0]->loadModel("gltf/instancing/box.gltf"));
    const Entity entity = models[0]->getEntity();

    Engine::setGpuInstancingEnabled(false);
    ASSERT_TRUE(render()) << "the box never finished loading";
    const int pipelinesOff = ObjectRender::getLivePipelineCount();

    Engine::setGpuInstancingEnabled(true);
    ASSERT_TRUE(render()) << "the box never loaded its batch variants";
    ASSERT_TRUE(scene.getComponent<MeshComponent>(entity).submeshes[0].batch);
    const SubmeshBatchVariants& loaded = *scene.getComponent<MeshComponent>(entity).submeshes[0].batch;
    ASSERT_NE(loaded.shaderProperties, 0u);
    const ShaderKey key = ShaderPool::getShaderKey(ShaderType::MESH, loaded.shaderProperties, loaded.shaderId);
    ASSERT_EQ(ShaderPool::getShaderState(key), ResourceLoadState::Finished);
    {
        const MeshComponent proto = scene.getComponent<MeshComponent>(entity);
        ASSERT_EQ(proto.submeshes[0].batch, scene.getComponent<MeshComponent>(entity).submeshes[0].batch);
        // the live mesh lets go of its variants (the copy still holds them)
        Engine::setGpuInstancingEnabled(false);
        ASSERT_TRUE(render()) << "the box never loaded again without GPU Instancing";
        EXPECT_FALSE(scene.getComponent<MeshComponent>(entity).submeshes[0].batch);
        EXPECT_TRUE(proto.submeshes[0].batch);
    }
    GpuEnvironment::drawFrames(2);
    EXPECT_EQ(ObjectRender::getLivePipelineCount(), pipelinesOff) << "the copy's batch pipelines outlived it";
    EXPECT_EQ(ShaderPool::getShaderState(key), ResourceLoadState::NotStarted) << "the copy's batch shader stayed in the pool";
    EXPECT_NO_ENGINE_ERRORS();
}

// A box's position-only shadow indices (spec S55 R5: its 24 vertices are 8 positions) are a GPU
// buffer of their own: each reload of the box makes them again, and the ones it let go of are
// destroyed (the device's alive buffers stay where they were)
TEST_F(InstancingGoldenGpu, ShadowIndicesFreedWithTheirMesh){
    JASPER_REQUIRE_GPU();
    struct DynamicBatchingOff{
        bool was = Engine::isDynamicBatching();
        DynamicBatchingOff(){ Engine::setDynamicBatching(false); }
        ~DynamicBatchingOff(){ Engine::setDynamicBatching(was); }
    } dynamicBatchingOff;
    sun.setShadowUpdateMode(ShadowUpdateMode::EVERY_FRAME);
    Primitive& box = add();
    box.createBox(1.0f, 1.0f, 1.0f);
    box.setPosition(0.0f, 0.5f, 0.0f);
    Primitive& floor = add();
    floor.createPlane(8.0f, 8.0f);
    ASSERT_TRUE(render()) << "the box never finished loading";
    const MeshComponent& mesh = box.getComponent<MeshComponent>();
    ASSERT_TRUE(mesh.submeshes[0].shadowIndices) << "no shadow pass drew the box";
    ASSERT_GT(mesh.submeshes[0].shadowIndices->count, 0u) << "the box's shadow indices did not pay off";
    const uint32_t buffers = SystemRender::getRenderStats(SystemRender::FRAME_STATS_FRAME).aliveBuffers;
    for (int reload = 1; reload <= 3; reload++){
        box.getComponent<MeshComponent>().needReload = true;
        ASSERT_TRUE(render()) << "the box never loaded again";
        ASSERT_TRUE(mesh.submeshes[0].shadowIndices);
        EXPECT_EQ(SystemRender::getRenderStats(SystemRender::FRAME_STATS_FRAME).aliveBuffers, buffers)
            << "alive buffers after reload " << reload;
    }
    EXPECT_NO_ENGINE_ERRORS();
}

// a Mesh that does not allow it draws alone, and the image is the same
TEST_F(InstancingGoldenGpu, MeshOptOutDrawsAlone){
    JASPER_REQUIRE_GPU();
    buildScene();
    for (std::unique_ptr<Primitive>& object : objects)
        object->setAllowGpuInstancing(false);
    for (std::unique_ptr<Model>& model : models)
        model->setAllowGpuInstancing(false);

    ASSERT_TRUE(render()) << "the scene never finished loading";
    EXPECT_EQ(SystemRender::getDrawBatchStats().instancedDraws, 0u);
    EXPECT_NO_ENGINE_ERRORS();
}

// The shadow maps and the camera's depth passes batch too (R1): the sun's shadows redrawn every
// frame (no shadow cache to keep them from the measured frame), the camera's depth pre-pass and
// SSAO's depth pass on. With GPU Instancing on, those passes draw the same instances in fewer
// draws, and their images (the shadow atlas's depth, the depth pre-pass's packed depth) and the
// frame are the same pixel for pixel as with it off.
TEST_F(InstancingGoldenGpu, ShadowAndDepthPassesBatch){
    JASPER_REQUIRE_GPU();
    sun.setShadowUpdateMode(ShadowUpdateMode::EVERY_FRAME);
    scene.setDepthPrepassEnabled(true);
    scene.setSSAOEnabled(true);
    buildScene();

    Engine::setGpuInstancingEnabled(false);
    ASSERT_TRUE(renderWithPass("depth pre-pass")) << "the scene never finished loading, or the depth pre-pass never ran";
    const PassCounts shadowOff = passCounts("shadow");
    const PassCounts depthOff = passCounts("depth pre-pass");
    const std::vector<uint8_t> frameOff = readInstancingTarget();
    const std::vector<uint8_t> shadowImageOff = passImage("shadow", 4);
    // the control: the atlas read again, nothing changed
    const std::vector<uint8_t> shadowImageOffAgain = passImage("shadow", 4);
    const std::vector<uint8_t> depthImageOff = passImage("depth pre-pass", 0);

    Engine::setGpuInstancingEnabled(true);
    ASSERT_TRUE(renderWithPass("depth pre-pass")) << "the batch variants never finished loading, or the depth pre-pass never ran";
    const PassCounts shadowOn = passCounts("shadow");
    const PassCounts depthOn = passCounts("depth pre-pass");
    const std::vector<uint8_t> frameOn = readInstancingTarget();
    const std::vector<uint8_t> shadowImageOn = passImage("shadow", 4);
    const std::vector<uint8_t> depthImageOn = passImage("depth pre-pass", 0);
    std::printf("[instancing] shadow: %u draws (%u instances) off, %u (%u) on; depth pre-pass: %u (%u) off, %u (%u) on\n",
                shadowOff.draws, shadowOff.instances, shadowOn.draws, shadowOn.instances,
                depthOff.draws, depthOff.instances, depthOn.draws, depthOn.instances);

    ASSERT_TRUE(shadowOff.found && shadowOn.found) << "the frame drew no shadow pass";
    ASSERT_TRUE(depthOff.found && depthOn.found) << "the frame drew no depth pre-pass";
    // the 36 grid Models in each: fewer draws, the same instances
    EXPECT_LT(shadowOn.draws + 30, shadowOff.draws);
    EXPECT_EQ(shadowOn.instances, shadowOff.instances);
    EXPECT_GT(shadowOn.instances, shadowOn.draws);
    EXPECT_LT(depthOn.draws + 30, depthOff.draws);
    EXPECT_EQ(depthOn.instances, depthOff.instances);

    const auto describe = [](const char* name, const std::vector<uint8_t>& image){
        uint8_t low = 255;
        uint8_t high = 0;
        for (size_t i = 0; i < image.size(); i += 4){
            low = std::min(low, image[i]);
            high = std::max(high, image[i]);
        }
        std::printf("[instancing] %s: %zu bytes, red %u..%u\n", name, image.size(), (unsigned)low, (unsigned)high);
    };
    describe("shadow atlas off", shadowImageOff);
    describe("shadow atlas off, again", shadowImageOffAgain);
    describe("shadow atlas on", shadowImageOn);
    ASSERT_FALSE(shadowImageOff.empty());
    ASSERT_FALSE(depthImageOff.empty());
    EXPECT_EQ(differentPixels(shadowImageOff, shadowImageOffAgain), 0u) << "the atlas read twice, nothing changed: the readback does not hold";
    EXPECT_EQ(differentPixels(shadowImageOff, shadowImageOn), 0u) << "shadow atlas pixels that differ";
    EXPECT_EQ(differentPixels(depthImageOff, depthImageOn), 0u) << "depth pre-pass pixels that differ";
    expectSameFrame(frameOff, frameOn, "frame pixels that differ");
    EXPECT_NO_ENGINE_ERRORS();
}

// Light Mode Tiled (S57): the batch variants take the colour program's 'Til' with its bindings, and
// the frame is the same pixel for pixel.
TEST_F(InstancingGoldenGpu, BatchedFrameMatchesUnderTiledLights){
    JASPER_REQUIRE_GPU();
    buildScene();
    std::vector<std::unique_ptr<Light>> lights;
    for (int i = 0; i < 12; i++){
        lights.push_back(std::make_unique<Light>(&scene));
        Light& light = *lights.back();
        light.setType(LightType::POINT);
        light.setPosition(-5.0f + 2.0f * (float)(i % 4), 1.5f, -4.0f + 3.0f * (float)(i / 4));
        light.setColor((i % 3) == 0 ? 1.0f : 0.3f, (i % 3) == 1 ? 1.0f : 0.3f, (i % 3) == 2 ? 1.0f : 0.3f);
        light.setIntensity(8.0f);
        light.setRange(4.0f);
    }
    LightingTiers::setLightMode(LightMode::TILED);

    Engine::setGpuInstancingEnabled(false);
    ASSERT_TRUE(render()) << "the scene never finished loading";
    ASSERT_TRUE(scene.getSystem<RenderSystem>()->getLightingStats().tiledLights);
    const std::vector<uint8_t> unbatched = readInstancingTarget();
    EXPECT_EQ(SystemRender::getDrawBatchStats().instancedDraws, 0u);

    Engine::setGpuInstancingEnabled(true);
    ASSERT_TRUE(render()) << "the batch variants never finished loading";
    ASSERT_TRUE(scene.getSystem<RenderSystem>()->getLightingStats().tiledLights);
    const std::vector<uint8_t> batched = readInstancingTarget();
    const DrawBatchStats stats = SystemRender::getDrawBatchStats();
    const Submesh& first = scene.getComponent<MeshComponent>(models[0]->getEntity()).submeshes[0];
    ASSERT_TRUE(first.batch) << "the box holds no batch variants";
    std::printf("[instancing] tiled: %u instanced draws for %u draws, batch properties %llx\n", stats.instancedDraws,
                stats.batchedInstances, (unsigned long long)first.batch->shaderProperties);
    EXPECT_NE(first.batch->shaderProperties & ShaderPool::getLightingProperty(ShaderPool::LightingFeature::TILED_LIGHTS), 0u);
    EXPECT_GT(stats.instancedDraws, 0u);
    EXPECT_GE(stats.batchedInstances, 30u);
    expectSameFrame(unbatched, batched, "pixels that differ with GPU Instancing on under Tiled lights");
    EXPECT_NO_ENGINE_ERRORS();
}

// A mesh mid-fade (S54 R6, contract C3) among draws that batch: it stays single draws on the fade
// variant, its dither and its levels the same pixel for pixel with GPU Instancing on and off, at the
// same fade time (a fixed frame delta).
TEST_F(InstancingGoldenGpu, FadingMeshAmongBatchesMatchesUnbatched){
    JASPER_REQUIRE_GPU();
    sun.setShadowUpdateMode(ShadowUpdateMode::EVERY_FRAME);
    scene.setMeshLodEnabled(true);
    scene.setMeshLodCrossFade(true);
    scene.setMeshLodCrossFadeDuration(0.5f);
    Engine::setFixedDeltatime(1.0 / 60.0);
    buildScene();
    Primitive sphere(&scene);
    sphere.createSphere(1.5f, 48, 24);
    sphere.setColor(0.85f, 0.55f, 0.2f);
    sphere.setPosition(0.0f, 2.5f, 3.0f);

    Engine::setGpuInstancingEnabled(false);
    ASSERT_TRUE(render()) << "the scene never finished loading";
    MeshComponent& mesh = sphere.getComponent<MeshComponent>();
    MeshComponent* fading = &mesh;
    ASSERT_TRUE(GpuEnvironment::runFrames([fading](){ return fading->numLods > 2; })) << "the sphere got no levels";
    // a step of its LOD Bias under 2x (a bigger jump in a frame is a camera cut, which snaps) from
    // level 0 to level 1
    const CameraComponent& cameraComponent = camera.getComponent<CameraComponent>();
    const float distance = mesh.worldAABB.distance(Vector3(0.0f, 7.0f, 11.0f));
    const float budget = scene.getMeshLodThreshold() * 2.0f * std::tan(cameraComponent.yfov * 0.5f) /
                         (float)GpuEnvironment::target().getHeight() * distance;
    ASSERT_GT(mesh.lodError[2], 1.6f * mesh.lodError[1]) << "the step must reach level 1 and stay there";
    const float biasFine = budget / (0.8f * mesh.lodError[1]);
    const float biasCoarse = budget / (1.25f * mesh.lodError[1]);

    // the sphere steady at level 0, its fade variant made; 15 frames into a fade
    const auto midFade = [&](uint32_t* steady){
        sphere.setLodBias(biasFine);
        EXPECT_TRUE(render());
        EXPECT_TRUE(GpuEnvironment::runFrames([fading](){ return fading->lodFadeReady; }, 600)) << "the fade variant was never made";
        GpuEnvironment::drawFrames(40);
        EXPECT_EQ(sphere.getCurrentLod(), 0);
        *steady = mesh.submeshes[0].render.getAppliedPipelineId();
        sphere.setLodBias(biasCoarse);
        GpuEnvironment::drawFrames(15);
        return readInstancingTarget();
    };

    uint32_t steadyOff = 0;
    const std::vector<uint8_t> unbatched = midFade(&steadyOff);
    EXPECT_EQ(scene.getSystem<RenderSystem>()->getLodStats().fadeDraws, 2u);
    EXPECT_EQ(SystemRender::getDrawBatchStats().instancedDraws, 0u);

    Engine::setGpuInstancingEnabled(true);
    uint32_t steadyOn = 0;
    const std::vector<uint8_t> batched = midFade(&steadyOn);
    const LodFrameStats lod = scene.getSystem<RenderSystem>()->getLodStats();
    const DrawBatchStats stats = SystemRender::getDrawBatchStats();
    std::printf("[instancing] mid-fade: %u fading, %u fade draws, %u instanced draws for %u draws\n", lod.fading, lod.fadeDraws,
                stats.instancedDraws, stats.batchedInstances);
    EXPECT_EQ(lod.fading, 1u);
    EXPECT_EQ(lod.fadeDraws, 2u) << "the fading mesh's two levels, single draws";
    EXPECT_NE(mesh.submeshes[0].render.getAppliedPipelineId(), steadyOn) << "a fading draw uses the fade variant";
    EXPECT_GT(stats.instancedDraws, 0u);
    EXPECT_GE(stats.batchedInstances, 30u);
    expectSameFrame(unbatched, batched, "pixels that differ mid-fade with GPU Instancing on");
    EXPECT_NO_ENGINE_ERRORS();
}

// Shadow maps cast about one detail level coarser (S54's SHADOW_LOD_COARSER, at the default Shadow LOD
// Bias 1): that factor is the error a level may have, and a level is the last one of the chain within
// that error (selectMeshLod). What that is in levels depends on how fast a generated chain's error
// grows: measured here across the range of distances where the choice changes.
TEST_F(InstancingGoldenGpu, ShadowLodCoarserIsOneLevel){
    JASPER_REQUIRE_GPU();
    scene.setMeshLodEnabled(true);
    // (a sphere of many triangles: S54's recipe stops a small mesh's chain early)
    Primitive sphere(&scene);
    sphere.createSphere(1.5f, 48, 24);
    const MeshComponent& mesh = sphere.getComponent<MeshComponent>();
    const MeshComponent* loaded = &mesh;
    ASSERT_TRUE(GpuEnvironment::runFrames([loaded](){ return loaded->numLods > 2; })) << "the sphere got no chain of levels: " << mesh.numLods;

    std::printf("[instancing] sphere: %u levels, errors", mesh.numLods);
    for (unsigned int l = 0; l < mesh.numLods; l++)
        std::printf(" %g", mesh.lodError[l]);
    std::printf("\n");
    ASSERT_GE(mesh.numLods, 3u);

    const auto levelWithin = [&mesh](float allowed){
        unsigned int level = 0;
        for (unsigned int l = 1; l < mesh.numLods; l++){
            if (mesh.lodError[l] > allowed)
                break;
            level = l;
        }
        return level;
    };
    // log-spaced, from where the first level comes in to where the last one has
    const float first = mesh.lodError[1];
    const float last = mesh.lodError[mesh.numLods - 1];
    ASSERT_GT(first, 0.0f);
    constexpr int STEPS = 256;
    constexpr float COARSER = 2.0f;   // RenderSystemShared.h's SHADOW_LOD_COARSER
    float coarser = 0.0f;
    for (int i = 0; i < STEPS; i++){
        const float allowed = first * std::pow(last / first, (float)i / (float)(STEPS - 1));
        coarser += (float)levelWithin(allowed * COARSER) - (float)levelWithin(allowed);
    }
    coarser /= (float)STEPS;
    std::printf("[instancing] a shadow map's budget: %.2f levels coarser on average\n", coarser);
    EXPECT_GE(coarser, 0.5f);
    EXPECT_LE(coarser, 1.5f);
    EXPECT_NO_ENGINE_ERRORS();
}

}  // namespace InstancingGoldenTest_cpp
