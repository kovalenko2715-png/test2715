// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT
//
// A model loading off the main thread (the editor's thumbnail strand, a game's
// Engine.startAsyncThread) asks ShaderPool for its variants and has SokolCmdQueue allocate its GPU
// objects, under the frames' semaphore (Engine::executeSceneOnce). What the main thread does
// outside a frame is not under it: an entity or a scene going away lets its variants go
// (ShaderPool::remove) and frees its GPU objects (sg_destroy_*). As in TexturePoolThreadsTest.cpp,
// these runs expect little beyond finishing: under SANITIZE=thread (docs/testing.md, Sanitizers) a
// race among them stops the run with its report, and without a sanitizer two threads writing one
// std::map, or one of sokol's free lists, take the process down sooner or later.

#include "Engine.h"
#include "Scene.h"
#include "object/Camera.h"
#include "object/Light.h"
#include "object/Model.h"
#include "object/Primitive.h"
#include "pool/ShaderPool.h"
#include "render/BufferRender.h"
#include "render/ShaderRender.h"
#include "render/SystemRender.h"
#include "subsystem/MeshSystem.h"

#include "GpuEnvironment.h"
#include "LogCapture.h"

#include "sokol_gfx.h"

#include "jobs/Primitives.h"

#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <cstdio>
#include <deque>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

namespace ShaderPoolThreadsTest_cpp {

using namespace jasperengine;
using namespace jasperengine::test;

namespace {

    // (a variant no build has: its properties are far past any real shader's)
    constexpr uint64_t BF18_PROPERTIES = 0xBF18ull << 40;

    // (six images, embedded, and few enough submeshes for a preview's one mesh)
    const char* const PREVIEW_MODEL = JASPER_TEST_REPO_DIR "/engine/tests/render/assets/khronos/AnisotropyRotationTest/glTF-Binary/AnisotropyRotationTest.glb";

    // the builder, for the run: every variant still building, but one whose build fails, its
    // every failEvery-th ask (its error is logged: few enough that the log's valve holds none back
    // for a later test to find)
    struct BuilderScope {
        std::atomic<int> failEvery{1};
        std::atomic<int> asks{0};
        explicit BuilderScope(ShaderKey failing){
            ShaderPool::setShaderBuilder([this, failing](ShaderKey key){
                ShaderBuildResult result;
                const bool fails = key == failing && asks.fetch_add(1) % failEvery.load() == 0;
                result.state = fails ? ResourceLoadState::Failed : ResourceLoadState::Loading;
                return result;
            });
        }
        ~BuilderScope(){
            ShaderPool::setShaderBuilder(nullptr);
        }
    };

}

// A thread asks for variants, and holds some, while another lets the same ones go and looks at
// them: what's held stays in the pool, what's not is gone, and a build failure is forgotten by remove()
TEST(ShaderPoolThreads, OneThreadAsksForVariantsWhileAnotherLetsThemGo){
    constexpr int variants = 4;
    constexpr int rounds = 300;
    const ShaderKey failing = ShaderPool::getShaderKey(ShaderType::BLIT, BF18_PROPERTIES + variants - 1);
    BuilderScope builder(failing);
    builder.failEvery = 32;

    std::atomic<bool> done{false};
    std::atomic<int> nulls{0};
    jobs::Event heldFirst, inspected;
    std::thread strand([&](){
        std::vector<std::shared_ptr<ShaderRender>> held;
        for (int round = 0; round < rounds; round++){
            for (int i = 0; i < variants; i++){
                std::shared_ptr<ShaderRender> shader = ShaderPool::get(ShaderType::BLIT, BF18_PROPERTIES + i);
                if (!shader)
                    nulls.fetch_add(1);
                if (round % 8 == 0)
                    held.push_back(std::move(shader));
            }
            if (round == 0){
                heldFirst.set();
                inspected.wait();
            }
            if (round % 8 == 7)
                held.clear();
        }
        done.store(true);
    });
    heldFirst.wait();
    ShaderPool::remove(ShaderType::BLIT, BF18_PROPERTIES);
    EXPECT_EQ(ShaderPool::getShaderState(ShaderPool::getShaderKey(ShaderType::BLIT, BF18_PROPERTIES)), ResourceLoadState::Loading);
    inspected.set();
    while (!done.load()){
        for (int i = 0; i < variants; i++){
            (void)ShaderPool::isShaderReady(ShaderType::BLIT, BF18_PROPERTIES + i);
            (void)ShaderPool::getShaderState(ShaderPool::getShaderKey(ShaderType::BLIT, BF18_PROPERTIES + i));
            (void)ShaderPool::isShaderBuildFailed(ShaderType::BLIT, BF18_PROPERTIES + i);
            ShaderPool::remove(ShaderType::BLIT, BF18_PROPERTIES + i);
        }
        ShaderKey found;
        (void)ShaderPool::findKeyOfHandle(0xBF18, found);
    }
    strand.join();
    EXPECT_EQ(nulls.load(), 0);

    // settled, one thread: an entry someone holds stays, and it goes with its last holder
    {
        std::shared_ptr<ShaderRender> shader = ShaderPool::get(ShaderType::BLIT, BF18_PROPERTIES);
        ShaderPool::remove(ShaderType::BLIT, BF18_PROPERTIES);
        EXPECT_EQ(ShaderPool::get(ShaderType::BLIT, BF18_PROPERTIES), shader);
    }
    EXPECT_EQ(ShaderPool::getShaderState(ShaderPool::getShaderKey(ShaderType::BLIT, BF18_PROPERTIES)), ResourceLoadState::Loading);
    ShaderPool::remove(ShaderType::BLIT, BF18_PROPERTIES);
    EXPECT_EQ(ShaderPool::getShaderState(ShaderPool::getShaderKey(ShaderType::BLIT, BF18_PROPERTIES)), ResourceLoadState::NotStarted);

    // the one that failed, until remove() forgets it
    builder.failEvery = 1;
    (void)ShaderPool::get(ShaderType::BLIT, BF18_PROPERTIES + variants - 1);
    EXPECT_TRUE(ShaderPool::isShaderBuildFailed(ShaderType::BLIT, BF18_PROPERTIES + variants - 1));
    ShaderPool::remove(ShaderType::BLIT, BF18_PROPERTIES + variants - 1);
    EXPECT_FALSE(ShaderPool::isShaderBuildFailed(ShaderType::BLIT, BF18_PROPERTIES + variants - 1));
    for (int i = 0; i < variants; i++)
        ShaderPool::remove(ShaderType::BLIT, BF18_PROPERTIES + i);
}

// What the lock on sokol's free lists costs (taken once for a GPU object made, once for one
// destroyed, never by a draw): a buffer's slot allocated and let go, nanoseconds per pair, printed
// as a [bench] line; a build before the lock prints what it was.
TEST(SokolPoolBenchGpu, AllocAndFree){
    JASPER_REQUIRE_GPU();
#if defined(JASPERENGINE_SANITIZE_ADDRESS) || defined(JASPERENGINE_SANITIZE_THREAD) || defined(JASPERENGINE_SANITIZE_UNDEFINED)
    constexpr int pairs = 2000;
#else
    constexpr int pairs = 2000000;
#endif
    for (int run = 0; run < 3; run++){
        const auto start = std::chrono::steady_clock::now();
        int freed = 0;
        for (int i = 0; i < pairs; i++){
            const sg_buffer buffer = sg_alloc_buffer();
            if (buffer.id != SG_INVALID_ID){
                sg_dealloc_buffer(buffer);
                freed++;
            }
        }
        const double ns = std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - start).count() / pairs;
        printf("[bench] a GPU pool's slot allocated and freed: %.1f ns per pair (%d freed)\n", ns, freed);
        EXPECT_EQ(freed, pairs);
    }
}

// A preview's load on its strand, every step as ProjectWindow takes it, while the main thread
// draws frames and, between them, frees: its own objects made for the purpose, a scene's meshes
// and textures and variants, and the previews the strand is done with while it loads the next.
TEST(ShaderPoolThreadsGpu, APreviewLoadsWhileTheMainThreadFreesGpuObjectsOutsideAFrame){
    JASPER_REQUIRE_GPU();
    // (what the frames leave made goes with them below: the suites after this one make their own)
    struct LeavesNoShaders {
        ~LeavesNoShaders(){
            GpuEnvironment::drawFrames(2);
            ShaderPool::clearUnused();
        }
    } leavesNoShaders;
    Scene scene;
    Camera camera(&scene);
    camera.setType(CameraType::CAMERA_PERSPECTIVE);
    camera.setPosition(0.0f, 2.2f, 2.6f);
    camera.setTarget(0.0f, 0.0f, 0.0f);
    camera.activate();
    Light sun(&scene);
    sun.setType(LightType::DIRECTIONAL);
    sun.setDirection(-0.5f, -1.0f, -0.3f);
    sun.setShadows(false);
    Primitive plane(&scene);
    plane.createPlane(1.0f, 1.0f);
    Engine::setScene(&scene);

    struct Preview {
        Scene scene{EntityPool::System};
        Camera camera{&scene};
        Light light{&scene};
        Model model{&scene};
    };
    constexpr int previews = 3;
    std::mutex finishedMutex;
    std::deque<Preview*> finished;
    std::atomic<bool> strandDone{false};
    std::thread strand([&](){
        for (int i = 0; i < previews; i++){
            Preview* preview = nullptr;
            {
                Engine::AsyncThreadScope loadScope;
                MeshSystem::setImageDecodeMaxDimension(256);
                preview = new Preview();
                preview->scene.setCamera(&preview->camera);
                preview->camera.setType(CameraType::CAMERA_PERSPECTIVE);
                preview->camera.setFramebufferSize(64, 64);
                preview->camera.setRenderToTexture(true);
                preview->light.setType(LightType::DIRECTIONAL);
                const bool loaded = preview->model.loadModel(PREVIEW_MODEL);
                MeshSystem::setImageDecodeMaxDimension(0);
                EXPECT_TRUE(loaded);
                {
                    Engine::AsyncThreadScope drawScope;
                    Engine::executeSceneOnce(&preview->scene);
                }
            }
            // the main thread frees it when it has drawn it: the next load does not wait for that
            std::lock_guard<std::mutex> lock(finishedMutex);
            finished.push_back(preview);
        }
        strandDone.store(true);
    });

    const auto freeFinishedPreview = [&](bool all){
        std::lock_guard<std::mutex> lock(finishedMutex);
        for (auto it = finished.begin(); it != finished.end();){
            if (all || !Engine::isSceneRunning(&(*it)->scene)){
                Engine::removeScene(&(*it)->scene);
                delete *it;
                it = finished.erase(it);
            }else{
                ++it;
            }
        }
    };

    while (!strandDone.load()){
        GpuEnvironment::drawFrames(1);

        // outside a frame from here on
        {
            float vertices[12] = {};
            BufferRender buffer;
            buffer.createBuffer(sizeof(vertices), vertices, BufferType::VERTEX_BUFFER, BufferUsage::IMMUTABLE);
            buffer.destroyBuffer();
        }
        {
            // a scene of its own, loaded by a frame and gone right after
            Scene other(EntityPool::System);
            Camera otherCamera(&other);
            other.setCamera(&otherCamera);
            otherCamera.setType(CameraType::CAMERA_PERSPECTIVE);
            otherCamera.setFramebufferSize(16, 16);
            otherCamera.setRenderToTexture(true);
            Primitive otherPlane(&other);
            otherPlane.createPlane(1.0f, 1.0f);
            // (the strand's model, for the same variants the strand asks for)
            Model otherModel(&other);
            EXPECT_TRUE(otherModel.loadModel(PREVIEW_MODEL));
            Engine::executeSceneOnce(&other);
            GpuEnvironment::drawFrames(1);
            Engine::removeScene(&other);
        }
        freeFinishedPreview(false);
    }
    strand.join();
    GpuEnvironment::drawFrames(2);
    freeFinishedPreview(true);
    GpuEnvironment::drawFrames(2);
    Engine::removeScene(&scene);
    EXPECT_NO_ENGINE_ERRORS();
}

// Two threads make the same new variant at once, as neither knows of the other: the main thread
// loads a scene outside a frame, which the frames' semaphore does not keep off a preview's strand
// loading its own. One makes the variant, the other finds it being made, and no GPU shader is left
// over by the one that lost (without a sanitizer too).
TEST(ShaderPoolThreadsGpu, TwoThreadsLoadScenesThatMakeTheSameNewVariant){
    JASPER_REQUIRE_GPU();
    struct LeavesNoShaders {
        ~LeavesNoShaders(){
            GpuEnvironment::drawFrames(2);
            ShaderPool::clearUnused();
        }
    } leavesNoShaders;
    Scene scene;
    Camera camera(&scene);
    camera.setType(CameraType::CAMERA_PERSPECTIVE);
    camera.activate();
    Engine::setScene(&scene);
    ASSERT_TRUE(GpuEnvironment::runFrames(nullptr, 4));

    struct Loaded {
        Scene scene{EntityPool::System};
        Camera camera{&scene};
        Primitive plane{&scene};
        Loaded(){
            scene.setCamera(&camera);
            camera.setType(CameraType::CAMERA_PERSPECTIVE);
            camera.setFramebufferSize(16, 16);
            camera.setRenderToTexture(true);
            plane.createPlane(1.0f, 1.0f);
        }
    };
    const auto aliveShaders = [](){ return sg_query_stats().total.shaders.alive; };
    const auto settle = [](){
        ShaderPool::clearUnused();
        // (what is destroyed goes when its creation ended, frames later)
        EXPECT_TRUE(GpuEnvironment::runFrames(nullptr, 4));
    };
    settle();
    const uint32_t aliveBefore = aliveShaders();

    constexpr int rounds = 12;
    for (int round = 0; round < rounds; round++){
        std::atomic<int> arrived{0};
        std::atomic<bool> done{false};
        Loaded* preview = nullptr;
        std::thread strand([&](){
            {
                Engine::AsyncThreadScope loadScope;
                preview = new Loaded();
                arrived.fetch_add(1);
                while (arrived.load() < 2)
                    std::this_thread::yield();
                Engine::executeSceneOnce(&preview->scene);
            }
            done.store(true);
        });
        {
            Loaded own;
            arrived.fetch_add(1);
            while (arrived.load() < 2)
                std::this_thread::yield();
            Engine::executeSceneOnce(&own.scene);
            // (a commit of the strand's queue waits for a frame)
            while (!done.load())
                GpuEnvironment::drawFrames(1);
            strand.join();
            GpuEnvironment::drawFrames(2);
            Engine::removeScene(&own.scene);
            Engine::removeScene(&preview->scene);
            delete preview;
        }
        settle();
    }
    EXPECT_EQ(aliveShaders(), aliveBefore) << "a GPU shader was left over";
    Engine::removeScene(&scene);
}

// A thread looks at a variant it holds while the main thread destroys it outside a frame (a shader
// hot reload, ShaderPool::destroyCustomShaders; a failed one retired by get()) and then makes it
// again. (The frames only between the rounds, with the thread waiting: on the real path it looks
// from inside Engine::executeSceneOnce, which the frames' semaphore keeps off them.)
TEST(ShaderPoolThreadsGpu, AThreadLooksAtAVariantTheMainThreadDestroys){
    JASPER_REQUIRE_GPU();
    std::shared_ptr<ShaderRender> shader = ShaderPool::get(ShaderType::BLIT, 0);
    ASSERT_TRUE(shader);
    ASSERT_TRUE(GpuEnvironment::runFrames([]{ return ShaderPool::get(ShaderType::BLIT, 0)->isCreated(); }, 600));
    EXPECT_EQ(ShaderPool::get(ShaderType::BLIT, 0), shader);

    constexpr int rounds = 20;
    std::atomic<int> looking{0};
    std::atomic<int> looked{0};
    std::atomic<bool> stop{false};
    std::thread strand([&](){
        Engine::AsyncThreadScope scope;
        int round = 0;
        while (!stop.load()){
            if (looking.load() <= round){
                std::this_thread::yield();
                continue;
            }
            round++;
            for (int i = 0; i < 200; i++){
                (void)shader->isCreated();
                (void)shader->isFailed();
                (void)shader->isPending();
                (void)shader->backend.get();
            }
            looked.store(round);
        }
    });
    for (int round = 1; round <= rounds; round++){
        looking.store(round);
        shader->destroyShader();
        while (looked.load() < round)
            std::this_thread::yield();
        EXPECT_FALSE(shader->isCreated());
        // made again, by the frames' get()
        ASSERT_TRUE(GpuEnvironment::runFrames([]{ return ShaderPool::get(ShaderType::BLIT, 0)->isCreated(); }, 600));
    }
    stop.store(true);
    // (its scope's end commits: a batch nobody executes would wait)
    GpuEnvironment::drawFrames(1);
    strand.join();
    GpuEnvironment::drawFrames(2);
    shader.reset();
    ShaderPool::remove(ShaderType::BLIT, 0);
}

// A variant asked for off the main thread is made by that thread's queue, later, on the main thread:
// the queued MAKE_SHADER reads the variant's sources and a queued cleanup writes to the variant. Let
// go before that batch runs, by that thread or by the main thread, the variant has to be there for
// them. (Under SANITIZE=address a heap-use-after-free stops the run.)
TEST(ShaderPoolThreadsGpu, AVariantLetGoBeforeTheQueueThatMakesItRuns){
    JASPER_REQUIRE_GPU();
    GpuEnvironment::drawFrames(1);
    for (const bool mainThreadLetsGo : {false, true}){
        ShaderPool::remove(ShaderType::BLIT, 0);
        ASSERT_EQ(ShaderPool::getShaderState(ShaderPool::getShaderKey(ShaderType::BLIT, 0)), ResourceLoadState::NotStarted);
        jobs::Event queued, letGo;
        std::atomic<bool> done{false};
        std::thread strand([&](){
            {
                Engine::AsyncThreadScope scope;
                // (compiled at runtime on some backends: a later get() queues it)
                const auto key = ShaderPool::getShaderKey(ShaderType::BLIT, 0);
                {
                    std::shared_ptr<ShaderRender> shader = ShaderPool::get(ShaderType::BLIT, 0);
                    while (!shader->loading.load() && ShaderPool::getShaderState(key) == ResourceLoadState::Loading){
                        std::this_thread::yield();
                        shader = ShaderPool::get(ShaderType::BLIT, 0);
                    }
                    EXPECT_TRUE(shader->loading.load());
                }
                if (mainThreadLetsGo){
                    queued.set();
                    letGo.wait();
                }else{
                    ShaderPool::remove(ShaderType::BLIT, 0);
                }
            }
            done.store(true);
        });
        if (mainThreadLetsGo){
            queued.wait();
            ShaderPool::remove(ShaderType::BLIT, 0);
            letGo.set();
        }
        // the batch runs here
        while (!done.load())
            GpuEnvironment::drawFrames(1);
        strand.join();
        GpuEnvironment::drawFrames(2);
        // whatever became of it, the pool still works and it goes when asked now
        ASSERT_TRUE(GpuEnvironment::runFrames([]{ return ShaderPool::get(ShaderType::BLIT, 0)->isCreated(); }, 600));
        ShaderPool::remove(ShaderType::BLIT, 0);
        EXPECT_EQ(ShaderPool::getShaderState(ShaderPool::getShaderKey(ShaderType::BLIT, 0)), ResourceLoadState::NotStarted);
    }
    GpuEnvironment::drawFrames(2);
}

}  // namespace ShaderPoolThreadsTest_cpp
