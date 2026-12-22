// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// Upload pacing on the real queue (spec S56 R8, AC3): queued textures larger than the budget are
// created over several frames, the readiness token completes once the last one ran, the
// cleanups of their data wait for them, and Engine::areScenesLoaded waits for the queue. A
// synchronous load on the main thread keeps to the same budget (#1365).

#include "Engine.h"
#include "Scene.h"
#include "component/MeshComponent.h"
#include "object/Camera.h"
#include "object/Primitive.h"
#include "render/SystemRender.h"
#include "sokol/SokolCmdQueue.h"
#include "subsystem/RenderSystem.h"
#include "texture/TextureData.h"

#include "GpuEnvironment.h"

#include "sokol_gfx.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <memory>
#include <string>
#include <vector>

namespace UploadBudgetGpuTest_cpp {

using namespace jasperengine;

namespace {

    constexpr int kUploadGpuSide = 512;
    constexpr uint64_t kUploadGpuBytes = (uint64_t)kUploadGpuSide * kUploadGpuSide * 4;

    class UploadBudgetScope {
    public:
        explicit UploadBudgetScope(uint64_t bytes): previous(SystemRender::getUploadBudget()){ SystemRender::setUploadBudget(bytes); }
        ~UploadBudgetScope(){ SystemRender::setUploadBudget(previous); }
    private:
        uint64_t previous;
    };

}

TEST(UploadBudgetGpu, QueuedTexturesSpreadAndTheTokenCompletes){
    JASPER_REQUIRE_GPU();
    // what an earlier test left queued runs first
    SystemRender::commitQueue();
    SystemRender::executeQueue();
    while (SystemRender::getDeferredUploadCount() > 0)
        SystemRender::executeQueue();

    UploadBudgetScope budget(kUploadGpuBytes + kUploadGpuBytes / 2);
    std::vector<std::vector<uint8_t>> pixels(4, std::vector<uint8_t>(kUploadGpuBytes, 0x80));
    std::vector<sg_image> images;
    int cleanups = 0;
    for (auto& data : pixels){
        sg_image_desc desc = {};
        desc.width = kUploadGpuSide;
        desc.height = kUploadGpuSide;
        desc.pixel_format = SG_PIXELFORMAT_RGBA8;
        desc.data.mip_levels[0] = {data.data(), data.size()};
        images.push_back(SokolCmdQueue::add_command_make_image(desc));
    }
    // a cleanup queued after them (TexturePool frees the pixels so): runs once they all exist
    SokolCmdQueue::schedule_cleanup([](void* counter){ (*static_cast<int*>(counter))++; }, &cleanups);
    const uint64_t token = SystemRender::getUploadToken();
    EXPECT_FALSE(SystemRender::isUploadTokenComplete(token));

    SystemRender::commitQueue();
    SystemRender::executeQueue();
    EXPECT_EQ(sg_query_image_state(images[0]), SG_RESOURCESTATE_VALID);
    EXPECT_EQ(sg_query_image_state(images[1]), SG_RESOURCESTATE_ALLOC) << "over the budget: the next frame";
    EXPECT_EQ(SystemRender::getUploadBytesLastFrame(), kUploadGpuBytes);
    EXPECT_EQ(SystemRender::getDeferredUploadCount(), 3u);
    EXPECT_FALSE(SystemRender::isUploadTokenComplete(token));

    int frames = 1;
    while (SystemRender::getDeferredUploadCount() > 0 && frames < 10){
        EXPECT_EQ(cleanups, 0) << "the cleanup waits for the creations before it";
        SystemRender::executeQueue();
        EXPECT_LE(SystemRender::getUploadBytesLastFrame(), kUploadGpuBytes + kUploadGpuBytes / 2);
        frames++;
    }
    EXPECT_EQ(frames, 4) << "one texture a frame";
    for (sg_image image : images)
        EXPECT_EQ(sg_query_image_state(image), SG_RESOURCESTATE_VALID);
    EXPECT_TRUE(SystemRender::isUploadTokenComplete(token));
    EXPECT_EQ(cleanups, 1) << "the frame of the last creation ran it";

    for (sg_image image : images)
        sg_destroy_image(image);
}

// A scene's first frame, loaded on the main thread (Async Loading off, the players' default), made
// every mesh's textures in that one frame: hundreds of megabytes in one long frame on a phone
// or the emulator, which a surface teardown then waited for (#1365). Past the frame's budget a
// mesh's load waits for the next frame, as for a texture still loading
TEST(UploadBudgetGpu, AMainThreadLoadSpreadsItsTexturesPastTheBudget){
    JASPER_REQUIRE_GPU();
    ASSERT_FALSE(Engine::isAsyncLoading());
    // a frame first: the engine's first frame applies the device tier's budget over a test's
    test::GpuEnvironment::drawFrames(1);
    UploadBudgetScope budget(kUploadGpuBytes + kUploadGpuBytes / 2);
    constexpr size_t TILES = 4;
    std::vector<std::vector<uint8_t>> pixels(TILES, std::vector<uint8_t>(kUploadGpuBytes, 0x80));
    Scene scene;
    Camera camera(&scene);
    camera.setPosition(0.0f, 0.0f, 6.0f);
    camera.setTarget(0.0f, 0.0f, 0.0f);
    camera.activate();
    std::vector<std::unique_ptr<Primitive>> tiles;
    for (size_t i = 0; i < TILES; i++){
        tiles.push_back(std::make_unique<Primitive>(&scene));
        tiles.back()->createPlane(1.0f, 1.0f);
        tiles.back()->setPosition((float)i * 1.2f - 1.8f, 0.0f, 0.0f);
        tiles.back()->setTexture("upload-budget-" + std::to_string(i),
                                 TextureData(kUploadGpuSide, kUploadGpuSide, (unsigned int)kUploadGpuBytes, ColorFormat::RGBA, 4, pixels[i].data()));
    }
    Engine::setScene(&scene);
    auto ready = [&](){
        size_t count = 0;
        for (const auto& tile : tiles)
            count += scene.getComponent<MeshComponent>(tile->getEntity()).submeshes[0].material.baseColorTexture.isReady() ? 1 : 0;
        return count;
    };
    size_t made = 0;
    size_t most = 0;
    for (int frame = 0; frame < 300 && made < TILES; frame++){
        test::GpuEnvironment::drawFrames(1);
        const size_t now = ready();
        most = std::max(most, now - made);
        made = now;
    }
    ASSERT_EQ(SystemRender::getUploadBudget(), kUploadGpuBytes + kUploadGpuBytes / 2) << "the test's budget held";
    EXPECT_EQ(made, TILES) << "every texture made";
    EXPECT_EQ(most, 1u) << "one texture a frame past the budget";
    Scene* current = &scene;
    EXPECT_TRUE(test::GpuEnvironment::runFrames([current](){ return current->getSystem<RenderSystem>()->isAllLoaded(); }));
    Engine::removeScene(&scene);
}

}  // namespace UploadBudgetGpuTest_cpp
