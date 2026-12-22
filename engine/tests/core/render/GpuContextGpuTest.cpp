// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// A view loss (an Android window or EGL context, a lost WebGL context) ends sokol and starts it
// again: its pools restart, and each slot's generation counter with them, so an object of the new
// context can get the very id an object of the lost one had. A wrapper still holding the old id
// (a scene kept off the engine at the loss, a script's texture) must not take the new object for
// its own: not created, and its destroy leaves the new object alone (#347).

#include "Engine.h"
#include "device/Device.h"
#include "Scene.h"
#include "component/MeshComponent.h"
#include "component/PointsComponent.h"
#include "jobs/Primitives.h"
#include "manager/SceneManager.h"
#include "object/Camera.h"
#include "object/Points.h"
#include "object/Primitive.h"
#include "pixelart/ScreenTransition.h"
#include "pool/MeshBufferPool.h"
#include "pool/ShaderPool.h"
#include "render/BufferRender.h"
#include "render/CameraRender.h"
#include "render/FramebufferRender.h"
#include "render/GpuCreation.h"
#include "render/SystemRender.h"
#include "render/TextureRender.h"
#include "script/LuaBinding.h"
#include "shader/ShaderVariantCollection.h"
#include "shader/RuntimeShaderCompiler.h"
#include "shader/ShaderWarmup.h"
#include "texture/Texture.h"
#include "texture/TextureData.h"
#include "subsystem/RenderSystem.h"
#include "texture/Framebuffer.h"

#include "GpuEnvironment.h"
#include "LogCapture.h"
#include "Readback.h"

#include <gtest/gtest.h>

#include "lua.hpp"
#include "LuaBridge.h"

#include <algorithm>
#include <cstdint>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <thread>
#include <vector>

namespace GpuContextGpuTest_cpp {

using namespace jasperengine;
using namespace jasperengine::test;

namespace {

    void loseTheView(){
        Engine::systemViewDestroyed();
        Engine::systemViewLoaded();
        Engine::systemViewChanged();
    }

    // Makes objects of the current context until one gets `id`: sokol hands a pool's free slots out
    // last-freed first, and each make of a slot raises its generation, so objects in other slots are
    // kept and the one in the old id's slot is made again until its generation reaches the old one.
    // The kept ones are returned with the match last (none when the pool never gave the id).
    template <typename T>
    std::vector<std::unique_ptr<T>> makeUntilId(uint32_t id, const std::function<bool(T&)>& make,
                                                const std::function<uint32_t(T&)>& idOf, const std::function<void(T&)>& destroy){
        std::vector<std::unique_ptr<T>> kept;
        const uint32_t slot = id & 0xFFFFu;
        for (int attempt = 0; attempt < 200000; attempt++){
            auto object = std::make_unique<T>();
            if (!make(*object))
                break;
            const uint32_t made = idOf(*object);
            if (made == id){
                kept.push_back(std::move(object));
                return kept;
            }
            if ((made & 0xFFFFu) == slot){
                // past the old generation: the id cannot come back
                if ((made >> 16) > (id >> 16))
                    break;
                destroy(*object);
            }else{
                kept.push_back(std::move(object));
            }
        }
        for (auto& object : kept)
            destroy(*object);
        kept.clear();
        return kept;
    }


    // A scene of its own colour: a box, its own points (a dynamic buffer) and a camera
    struct ColouredScene {
        Scene scene;
        Camera camera{&scene};
        Primitive box{&scene};
        Points points{&scene};

        explicit ColouredScene(float r, float g, float b){
            scene.setBackgroundColor(0.05f, 0.05f, 0.08f, 1.0f);
            camera.setType(CameraType::CAMERA_PERSPECTIVE);
            camera.setPosition(0.0f, 0.0f, 6.0f);
            camera.setTarget(0.0f, 0.0f, 0.0f);
            camera.activate();
            box.createBox(1.5f, 1.5f, 1.5f);
            box.setColor(r, g, b);
            box.setReceiveLights(false);
            points.addPoint(Vector3(1.8f, 0.0f, 0.0f), Vector4(g, b, r, 1.0f), 40.0f);
        }

        bool settle(){
            Scene* current = &scene;
            const bool loaded = GpuEnvironment::runFrames([current](){ return current->getSystem<RenderSystem>()->isAllLoaded(); });
            GpuEnvironment::drawFrames(2);
            return loaded;
        }
    };

    std::vector<uint8_t> drawnFrame(){
        GpuEnvironment::drawFrames(2);
        Framebuffer& target = GpuEnvironment::target();
        std::vector<uint8_t> rgba;
        EXPECT_TRUE(readTexture(target.getRender().getColorTexture(), (int)target.getWidth(), (int)target.getHeight(), rgba));
        return rgba;
    }

    size_t differingPixels(const std::vector<uint8_t>& a, const std::vector<uint8_t>& b){
        if (a.size() != b.size())
            return std::max(a.size(), b.size()) / 4;
        size_t differ = 0;
        for (size_t i = 0; i + 3 < a.size(); i += 4){
            for (int c = 0; c < 3; c++){
                if (std::abs((int)a[i + c] - (int)b[i + c]) > 2){
                    differ++;
                    break;
                }
            }
        }
        return differ;
    }

    // What a scene holds of a render context: each mesh and points either made again at its next
    // load (released) or holding objects of the current context
    void expectNothingOfALostContext(Scene& scene, const std::string& when){
        auto meshes = scene.getComponentArray<MeshComponent>();
        for (int i = 0; i < (int)meshes->size(); i++){
            MeshComponent& mesh = meshes->getComponentFromIndex(i);
            EXPECT_TRUE(!mesh.loaded || mesh.needReload) << when << ": a mesh still loaded with the lost context's objects";
            for (unsigned int b = 0; b < mesh.numExternalBuffers; b++){
                const BufferRender& render = *mesh.eBuffers[b].getRender();
                EXPECT_FALSE(render.shared && render.shared->context != SystemRender::getContextId())
                    << when << ": a mesh buffer on a shared GPU buffer of the lost context";
            }
        }
        auto points = scene.getComponentArray<PointsComponent>();
        for (int i = 0; i < (int)points->size(); i++){
            PointsComponent& component = points->getComponentFromIndex(i);
            EXPECT_TRUE(!component.loaded || component.needReload) << when << ": points still loaded with the lost context's objects";
        }
    }

    // a 2x2 image on a scene's box (a texture of its own, as a game's scene has)
    uint8_t gpuContextTexels[16] = {250, 40, 40, 255, 40, 250, 40, 255, 40, 40, 250, 255, 250, 250, 40, 255};
    void paintBox(ColouredScene& made, const std::string& id){
        made.box.setTexture(id, TextureData(2, 2, sizeof(gpuContextTexels), ColorFormat::RGBA, 4, gpuContextTexels));
    }

    // every buffer of a scene's meshes and points is a live object of the current context
    void expectOwnObjectsAlive(Scene& scene, const std::string& when){
        auto meshes = scene.getComponentArray<MeshComponent>();
        for (int i = 0; i < (int)meshes->size(); i++){
            MeshComponent& mesh = meshes->getComponentFromIndex(i);
            for (unsigned int b = 0; b < mesh.numExternalBuffers; b++)
                EXPECT_TRUE(mesh.eBuffers[b].getRender()->isCreated()) << when << ": a mesh buffer was destroyed";
        }
        auto points = scene.getComponentArray<PointsComponent>();
        for (int i = 0; i < (int)points->size(); i++)
            EXPECT_TRUE(points->getComponentFromIndex(i).buffer.getRender()->isCreated()) << when << ": a points buffer was destroyed";
    }

    std::string runContextLua(lua_State* L, const std::string& code){
        if (luaL_loadstring(L, code.c_str()) != LUA_OK || lua_pcall(L, 0, 0, 0) != LUA_OK){
            std::string error = lua_tostring(L, -1) ? lua_tostring(L, -1) : "(error)";
            lua_pop(L, 1);
            return error;
        }
        return std::string();
    }

    // a warm-up list of these entries (key text, custom shader name), as an export records it
    std::string warmupList(const std::vector<std::pair<ShaderKey, std::string>>& entries){
        std::string shaders;
        for (const auto& [key, custom] : entries)
            shaders += std::string(shaders.empty() ? "" : ",") + "{\"custom\":\"" + custom + "\",\"key\":\"" +
                       ShaderPool::getShaderKeyText(key) + "\"}";
        return "{\"engine\":\"jasperengine\",\"pipelines\":[],\"shaders\":[" + shaders + "],\"version\":1}";
    }

    // the warm-up replays its list to the end (ready or failed)
    bool warmUpToTheEnd(){
        return GpuEnvironment::runFrames([](){ return ShaderWarmup::isDone(); }, 6000);
    }

    size_t unavailableCustomShaderErrors(const LogCapture& log){
        size_t count = 0;
        for (const auto& entry : log.errors())
            count += entry.message.find("Custom shader project or path is unavailable") != std::string::npos ? 1 : 0;
        return count;
    }

    bool makeBuffer(BufferRender& buffer){
        std::vector<uint8_t> bytes(256, 7);
        return buffer.createBuffer((unsigned int)bytes.size(), bytes.data(), BufferType::VERTEX_BUFFER, BufferUsage::IMMUTABLE);
    }

    // an environment variable of a death test's child, before its GPU is set up
    void setChildEnv(const char* name, const char* value){
    #if defined(_WIN32)
        _putenv_s(name, value);
    #else
        setenv(name, value, 1);
    #endif
    }

    bool makeTexture(TextureRender& texture){
        uint8_t pixel[4] = {200, 40, 30, 255};
        void* data[1] = {pixel};
        size_t size[1] = {sizeof(pixel)};
        return texture.createTexture("GpuContextGpu|texture", 1, 1, ColorFormat::RGBA, TextureType::TEXTURE_2D, 1, data, size,
                                     TextureFilter::NEAREST, TextureFilter::NEAREST, TextureWrap::CLAMP_TO_EDGE, TextureWrap::CLAMP_TO_EDGE);
    }

}

TEST(GpuContextGpu, ABufferOfTheLostContextIsNotTheNewOneWithItsId){
    JASPER_REQUIRE_GPU();
    BufferRender old;
    ASSERT_TRUE(makeBuffer(old));
    ASSERT_TRUE(old.isCreated());
    const uint32_t id = old.backend.get().id;

    loseTheView();
    auto made = makeUntilId<BufferRender>(id, makeBuffer, [](BufferRender& b){ return b.backend.get().id; },
                                          [](BufferRender& b){ b.destroyBuffer(); });
    ASSERT_FALSE(made.empty()) << "no buffer of the new context got the old id " << id;
    BufferRender& fresh = *made.back();
    ASSERT_EQ(fresh.backend.get().id, id);

    EXPECT_FALSE(old.isCreated()) << "a buffer of the lost context took the new buffer with its id for its own";
    old.destroyBuffer();
    EXPECT_TRUE(fresh.isCreated()) << "destroying a buffer of the lost context destroyed the new buffer with its id";

    for (auto& buffer : made)
        buffer->destroyBuffer();
}

TEST(GpuContextGpu, ATextureOfTheLostContextIsNotTheNewOneWithItsId){
    JASPER_REQUIRE_GPU();
    TextureRender old;
    ASSERT_TRUE(makeTexture(old));
    SystemRender::commitQueue();
    SystemRender::executeQueue();
    ASSERT_TRUE(old.isCreated());
    const uint32_t id = old.backend.get().id;

    loseTheView();
    auto made = makeUntilId<TextureRender>(id, makeTexture, [](TextureRender& t){ return t.backend.get().id; },
                                           [](TextureRender& t){ t.destroyTexture(); });
    ASSERT_FALSE(made.empty()) << "no texture of the new context got the old id " << id;
    TextureRender& fresh = *made.back();
    ASSERT_EQ(fresh.backend.get().id, id);

    EXPECT_FALSE(old.isCreated()) << "a texture of the lost context took the new texture with its id for its own";
    old.destroyTexture();
    EXPECT_TRUE(fresh.isCreated()) << "destroying a texture of the lost context destroyed the new texture with its id";

    for (auto& texture : made)
        texture->destroyTexture();
}

// a render target's images (a post-process target, a shadow map, a script's Render Texture)
TEST(GpuContextGpu, AFramebufferOfTheLostContextLeavesTheNewImageWithItsIdAlone){
    JASPER_REQUIRE_GPU();
    FramebufferRender old;
    ASSERT_TRUE(old.createFramebuffer(TextureType::TEXTURE_2D, 8, 8, TextureFilter::NEAREST, TextureFilter::NEAREST,
                                      TextureWrap::CLAMP_TO_EDGE, TextureWrap::CLAMP_TO_EDGE, false));
    ASSERT_TRUE(old.isCreated());
    const uint32_t id = old.getColorTexture().backend.get().id;

    loseTheView();
    auto made = makeUntilId<TextureRender>(id, makeTexture, [](TextureRender& t){ return t.backend.get().id; },
                                           [](TextureRender& t){ t.destroyTexture(); });
    ASSERT_FALSE(made.empty()) << "no image of the new context got the old target's id " << id;
    TextureRender& fresh = *made.back();
    ASSERT_EQ(fresh.backend.get().id, id);

    EXPECT_FALSE(old.isCreated()) << "a target of the lost context counts as created";
    old.destroyFramebuffer();
    EXPECT_TRUE(fresh.isCreated()) << "destroying a target of the lost context destroyed the new image with its id";

    for (auto& texture : made)
        texture->destroyTexture();
}

// A scene a script or a transition keeps off the engine when the view goes, destroyed later (a
// scene change, Stop): its teardown must not destroy what the new context gave its old ids
TEST(GpuContextGpu, ASceneKeptOffTheEngineAcrossAViewLossDestroysNothingOfTheNewContext){
    JASPER_REQUIRE_GPU();
    auto kept = std::make_unique<Scene>();
    uint32_t id = 0;
    {
        Camera camera(kept.get());
        camera.setPosition(0.0f, 0.0f, 4.0f);
        camera.setTarget(0.0f, 0.0f, 0.0f);
        camera.activate();
        Points points(kept.get());
        points.addPoint(Vector3(0.0f, 0.0f, 0.0f), Vector4(1.0f, 0.5f, 0.2f, 1.0f), 1.0f);
        Engine::setScene(kept.get());
        Scene* current = kept.get();
        ASSERT_TRUE(GpuEnvironment::runFrames([current](){ return current->getSystem<RenderSystem>()->isAllLoaded(); }));
        GpuEnvironment::drawFrames(2);
        // (its points buffer is its own: dynamic, never shared)
        id = points.getComponent<PointsComponent>().buffer.getRender()->backend.get().id;
        ASSERT_NE(id, 0u);
        Engine::removeScene(kept.get());
        // the entities stay with the scene
        camera.setEntityOwned(false);
        points.setEntityOwned(false);
    }

    loseTheView();
    auto made = makeUntilId<BufferRender>(id, makeBuffer, [](BufferRender& b){ return b.backend.get().id; },
                                          [](BufferRender& b){ b.destroyBuffer(); });
    ASSERT_FALSE(made.empty()) << "no buffer of the new context got the old id " << id;
    BufferRender& fresh = *made.back();

    kept.reset();
    EXPECT_TRUE(fresh.isCreated()) << "the teardown of a scene kept across the view loss destroyed a buffer of the new context";

    for (auto& buffer : made)
        buffer->destroyBuffer();
}

// The invariant: right after a view loss and before any frame, no live scene, on the engine or off
// it (kept by a script or a transition), holds the lost context's objects; each shown afterwards
// draws what it drew before. The scenes share their shaders and materials (no variant is made
// again that could hide a kept handle)
TEST(GpuContextGpu, AfterAViewLossNoLiveSceneHoldsTheLostContextsObjects){
    JASPER_REQUIRE_GPU();
    LogCapture log;
    auto shown = std::make_unique<ColouredScene>(0.9f, 0.3f, 0.2f);
    auto kept = std::make_unique<ColouredScene>(0.2f, 0.8f, 0.3f);
    auto unloaded = std::make_unique<ColouredScene>(0.2f, 0.3f, 0.9f);

    Engine::setScene(&kept->scene);
    ASSERT_TRUE(kept->settle());
    const std::vector<uint8_t> keptFrame = drawnFrame();
    Engine::removeScene(&kept->scene);
    Engine::setScene(&shown->scene);
    ASSERT_TRUE(shown->settle());
    const std::vector<uint8_t> shownFrame = drawnFrame();
    EXPECT_GT(differingPixels(keptFrame, shownFrame), 0u);

    Engine::systemViewDestroyed();
    expectNothingOfALostContext(kept->scene, "a scene off the engine, as the view goes");
    Engine::systemViewLoaded();
    Engine::systemViewChanged();
    expectNothingOfALostContext(kept->scene, "a scene off the engine, as the view comes back");
    // Cached vertices can still draw after the point data has been lost.
    EXPECT_EQ(shown->points.getNumPoints(), 1u);
    EXPECT_EQ(kept->points.getNumPoints(), 1u);

    ASSERT_TRUE(shown->settle()) << log.describeErrors();
    EXPECT_EQ(differingPixels(shownFrame, drawnFrame()), 0u) << "the scene on the engine after the view loss";
    Engine::removeScene(&shown->scene);
    Engine::setScene(&kept->scene);
    ASSERT_TRUE(kept->settle()) << log.describeErrors();
    EXPECT_EQ(differingPixels(keptFrame, drawnFrame()), 0u) << "the scene kept off the engine, shown after the view loss";
    Engine::removeScene(&kept->scene);
    Engine::setScene(&unloaded->scene);
    EXPECT_TRUE(unloaded->settle()) << "a scene made before the view loss and loaded after it";
    Engine::removeScene(&unloaded->scene);

    kept.reset();
    shown.reset();
    unloaded.reset();
    EXPECT_TRUE(log.errors().empty()) << log.describeErrors();
}

// A view loss during a screen transition's load (Transition.loadScene, the arcade port's every
// scene change): covered, the new stack loaded and the old scene kept alive off the engine (an
// exported game keeps a stack's scenes while another stack involves them). The new scene, the
// rest of the transition and the old scene shown again draw what they drew before
TEST(GpuContextGpu, AViewLossDuringATransitionsLoadLeavesEverySceneItsOwnObjects){
    JASPER_REQUIRE_GPU();
    LogCapture log;
    auto first = std::make_unique<ColouredScene>(0.9f, 0.6f, 0.1f);
    auto second = std::make_unique<ColouredScene>(0.1f, 0.6f, 0.9f);
    Scene* firstScene = &first->scene;
    Scene* secondScene = &second->scene;
    SceneManager::registerScene(57901, "ContextFirst", [firstScene](){
        SceneManager::setScenePtr(57901, firstScene);
        Engine::setScene(firstScene);
    });
    SceneManager::registerScene(57902, "ContextSecond", [secondScene](){
        SceneManager::setScenePtr(57902, secondScene);
        Engine::setScene(secondScene);
    });
    pixelart::ScreenTransition::reset();
    pixelart::ScreenTransition::setEngineDrawEnabled(true);

    ASSERT_TRUE(SceneManager::loadScene(57901));
    GpuEnvironment::drawFrames(1);
    ASSERT_TRUE(first->settle());
    const std::vector<uint8_t> firstFrame = drawnFrame();
    ASSERT_TRUE(SceneManager::loadScene(57902));
    GpuEnvironment::drawFrames(1);
    ASSERT_TRUE(second->settle());
    const std::vector<uint8_t> secondFrame = drawnFrame();
    ASSERT_TRUE(SceneManager::loadScene(57901));
    GpuEnvironment::drawFrames(1);
    ASSERT_TRUE(first->settle());

    pixelart::ScreenTransition::loadScene("ContextSecond", pixelart::TransitionKind::FADE, 0.2f);
    ASSERT_TRUE(GpuEnvironment::runFrames([secondScene](){
        return pixelart::ScreenTransition::isCovered() && Engine::isSceneRunning(secondScene);
    }, 600)) << "the transition never covered and loaded the second scene";
    ASSERT_FALSE(Engine::isSceneRunning(firstScene));

    loseTheView();
    expectNothingOfALostContext(*firstScene, "the scene the transition's load took off the engine");
    ASSERT_TRUE(GpuEnvironment::runFrames([](){ return !pixelart::ScreenTransition::isActive(); }, 600)) << "the transition never ended";
    ASSERT_TRUE(second->settle()) << log.describeErrors();
    EXPECT_EQ(differingPixels(secondFrame, drawnFrame()), 0u) << "the scene loaded under the transition";

    ASSERT_TRUE(SceneManager::loadScene(57901));
    GpuEnvironment::drawFrames(1);
    ASSERT_TRUE(first->settle()) << log.describeErrors();
    EXPECT_EQ(differingPixels(firstFrame, drawnFrame()), 0u) << "the scene the transition replaced, shown again";

    pixelart::ScreenTransition::reset();
    Engine::removeAllScenes();
    SceneManager::clearAll();
    first.reset();
    second.reset();
    EXPECT_TRUE(log.errors().empty()) << log.describeErrors();
}

// A scene a game's loading thread is building when the view goes (not on the engine, never loaded):
// the view loss leaves it to its builder, and once shown it draws what the same scene built without
// a loss draws, nothing of it left in the lost context
TEST(GpuContextGpu, ASceneBuiltOnALoadingThreadAcrossAViewLossDrawsAsOneBuiltAfterIt){
    JASPER_REQUIRE_GPU();
    LogCapture log;
    static uint8_t texels[16] = {250, 40, 40, 255, 40, 250, 40, 255, 40, 40, 250, 255, 250, 250, 40, 255};
    auto build = [](ColouredScene& made){
        made.box.setTexture("GpuContextGpu|built", TextureData(2, 2, sizeof(texels), ColorFormat::RGBA, 4, texels));
    };

    std::vector<uint8_t> reference;
    {
        ColouredScene plain(0.8f, 0.8f, 0.8f);
        build(plain);
        Engine::setScene(&plain.scene);
        ASSERT_TRUE(plain.settle());
        reference = drawnFrame();
        Engine::removeScene(&plain.scene);
    }

    std::unique_ptr<ColouredScene> built;
    jobs::Event started, resume, finished;
    std::thread loading([&](){
        {
            Engine::AsyncThreadScope scope;
            built = std::make_unique<ColouredScene>(0.8f, 0.8f, 0.8f);
            started.set();
            resume.wait();
            build(*built);
        }
        finished.set();
    });
    started.wait();
    loseTheView();
    resume.set();
    const bool ready = GpuEnvironment::runFrames([&finished](){ return finished.isSet(); });
    loading.join();
    ASSERT_TRUE(ready);

    Engine::setScene(&built->scene);
    ASSERT_TRUE(built->settle()) << log.describeErrors();
    EXPECT_EQ(differingPixels(reference, drawnFrame()), 0u) << "a scene built on a loading thread across the view loss";
    Engine::removeScene(&built->scene);
    built.reset();
    EXPECT_TRUE(log.errors().empty()) << log.describeErrors();
}

// The arcade port's order (#347): the view goes while a scene is shown; after the resume a
// Transition.loadScene covers, and its load deletes the scene shown before the loss right after
// the next one is set, while that one loads (SceneFlow.load). Both scenes are made the same way in
// a fresh context, so the next one's objects get the ids the old one had: the old one's teardown
// must leave them alone, and the next scene draws what a scene like it draws on its own
TEST(GpuContextGpu, ASceneOfTheLostContextDeletedUnderATransitionsLoadLeavesTheNextSceneWhole){
    JASPER_REQUIRE_GPU();
    LogCapture log;
    std::unique_ptr<ColouredScene> menu;
    std::unique_ptr<ColouredScene> game;
    SceneManager::registerScene(57911, "ContextMenu", [&menu](){
        menu = std::make_unique<ColouredScene>(0.9f, 0.6f, 0.1f);
        paintBox(*menu, "GpuContextGpu|menu");
        SceneManager::setScenePtr(57911, &menu->scene);
        Engine::setScene(&menu->scene);
    });
    SceneManager::registerScene(57912, "ContextGame", [&menu, &game](){
        game = std::make_unique<ColouredScene>(0.1f, 0.6f, 0.9f);
        paintBox(*game, "GpuContextGpu|game");
        SceneManager::setScenePtr(57912, &game->scene);
        Engine::setScene(&game->scene);
        // the scene before goes as the next one starts loading
        SceneManager::removeScenePtr(57911);
        menu.reset();
    });
    pixelart::ScreenTransition::reset();
    pixelart::ScreenTransition::setEngineDrawEnabled(true);

    // the menu is made by a transition's load in a fresh context, as the game will be after the loss
    loseTheView();
    pixelart::ScreenTransition::loadScene("ContextMenu", pixelart::TransitionKind::FADE, 0.1f);
    ASSERT_TRUE(GpuEnvironment::runFrames([&menu](){ return menu && !pixelart::ScreenTransition::isActive(); }, 600))
        << "the transition to the menu never ended";
    ASSERT_TRUE(menu->settle()) << log.describeErrors();

    loseTheView();
    pixelart::ScreenTransition::loadScene("ContextGame", pixelart::TransitionKind::FADE, 0.1f);
    ASSERT_TRUE(GpuEnvironment::runFrames([&game](){ return game && !pixelart::ScreenTransition::isActive(); }, 600))
        << "the transition to the game never ended";
    ASSERT_FALSE(menu);
    ASSERT_TRUE(game->settle()) << log.describeErrors();
    expectOwnObjectsAlive(game->scene, "the scene loaded as the one before the loss was deleted");
    const std::vector<uint8_t> gameFrame = drawnFrame();

    pixelart::ScreenTransition::reset();
    Engine::removeAllScenes();
    SceneManager::clearAll();
    game.reset();
    ColouredScene alone(0.1f, 0.6f, 0.9f);
    paintBox(alone, "GpuContextGpu|alone");
    Engine::setScene(&alone.scene);
    ASSERT_TRUE(alone.settle());
    EXPECT_EQ(differingPixels(drawnFrame(), gameFrame), 0u) << "the scene loaded as the one before the loss was deleted";
    Engine::removeScene(&alone.scene);
    EXPECT_TRUE(log.errors().empty()) << log.describeErrors();
}

// What a script holds across a view loss, let go of later by itself or by the garbage collector at
// any time: a render target it made (FramebufferRender, destroyed by id) and a Texture (a pool
// entry by name: what it draws is asked of the pool each time, and its collection destroys
// nothing). Neither may destroy, or draw, what the new context gave their ids or their name
TEST(GpuContextGpu, WhatLuaHoldsAcrossAViewLossLeavesTheNewContextsObjectsAlone){
    JASPER_REQUIRE_GPU();
    LogCapture log;
    lua_State* L = LuaBinding::getLuaState();
    ASSERT_NE(L, nullptr);
    // a fresh context first: what the script makes takes the first slots, which the next context
    // hands out again first (else its ids sit under thousands of live ones)
    loseTheView();
    static uint8_t luaTexels[16] = {200, 30, 30, 255, 30, 200, 30, 255, 30, 30, 200, 255, 200, 200, 30, 255};
    const std::string id = "GpuContextGpu|lua";
    luabridge::setGlobal(L, Texture(id, TextureData(2, 2, sizeof(luaTexels), ColorFormat::RGBA, 4, luaTexels)), "contextHeldTexture");
    ASSERT_EQ(runContextLua(L, R"(
        assert(contextHeldTexture:getRender(TextureRender()) ~= nil, "the held texture made its image")
        contextHeldTarget = FramebufferRender()
        assert(contextHeldTarget:createFramebuffer(TextureType.TEXTURE_2D, 8, 8, TextureFilter.NEAREST, TextureFilter.NEAREST,
                                                   TextureWrap.CLAMP_TO_EDGE, TextureWrap.CLAMP_TO_EDGE, false), "the target was made")
    )"), "");
    FramebufferRender* held = luabridge::getGlobal(L, "contextHeldTarget").unsafe_cast<FramebufferRender*>();
    ASSERT_NE(held, nullptr);
    const uint32_t targetId = held->getColorTexture().backend.get().id;
    ASSERT_NE(targetId, 0u);

    loseTheView();
    // the new context: the same texture asked for by name, and an image on the target's old id
    Texture fresh(id, TextureData(2, 2, sizeof(luaTexels), ColorFormat::RGBA, 4, luaTexels));
    TextureRender* freshRender = fresh.getRender();
    ASSERT_NE(freshRender, nullptr);
    SystemRender::commitQueue();
    SystemRender::executeQueue();
    ASSERT_TRUE(freshRender->isCreated());
    auto made = makeUntilId<TextureRender>(targetId, makeTexture, [](TextureRender& t){ return t.backend.get().id; },
                                           [](TextureRender& t){ t.destroyTexture(); });
    ASSERT_FALSE(made.empty()) << "no image of the new context got the target's old id " << targetId;
    TextureRender& onTargetId = *made.back();

    EXPECT_FALSE(held->isCreated()) << "the script's target of the lost context counts as created";
    // used before it is let go: the held Texture draws the new context's image of its name
    EXPECT_EQ(runContextLua(L, R"(
        assert(contextHeldTexture:getRender(TextureRender()) ~= nil, "the held texture still answers")
        assert(not contextHeldTarget:isCreated(), "the target of the lost context is not created")
    )"), "");
    EXPECT_EQ(luabridge::getGlobal(L, "contextHeldTexture").unsafe_cast<Texture*>()->getRender(), freshRender)
        << "the held texture draws its name's image of the new context";
    // let go: the target by the script, then both by the collector
    EXPECT_EQ(runContextLua(L, R"(
        contextHeldTarget:destroyFramebuffer()
        contextHeldTarget = nil
        contextHeldTexture = nil
        collectgarbage()
        collectgarbage()
    )"), "");
    EXPECT_TRUE(onTargetId.isCreated()) << "the script's target of the lost context destroyed the new image with its id";
    EXPECT_TRUE(freshRender->isCreated()) << "the collected texture destroyed the new context's image of its name";

    for (auto& texture : made)
        texture->destroyTexture();
    fresh.destroy();
    EXPECT_TRUE(log.errors().empty()) << log.describeErrors();
}

// A texture a script writes (#1059, docs/specs/texture-pixel-writes.md AC3) across a view loss: its
// pixels stay on the CPU, so the image made again after the loss holds every write; and the next
// apply() goes up again, through a stream image of the new context
TEST(GpuContextGpu, AWrittenTextureKeepsItsPixelsAcrossAViewLoss){
    JASPER_REQUIRE_GPU();
    LogCapture log;
    lua_State* L = LuaBinding::getLuaState();
    ASSERT_NE(L, nullptr);
    // the uploads go up in a scene's update (RenderSystem)
    ColouredScene shown(0.2f, 0.3f, 0.9f);
    Engine::setScene(&shown.scene);
    struct Leave{
        Scene* scene;
        lua_State* L;
        ~Leave(){
            runContextLua(L, "contextPixels = nil collectgarbage() collectgarbage()");
            Engine::removeScene(scene);
        }
    } leave{&shown.scene, L};
    ASSERT_TRUE(shown.settle());
    // 2 x 2: red, the top-right texel blue
    ASSERT_EQ(runContextLua(L, R"lua(
        contextPixels = Texture.create(2, 2)
        contextPixels.minFilter = TextureFilter.NEAREST
        contextPixels.magFilter = TextureFilter.NEAREST
        contextPixels:fillRect(0, 0, 2, 2, 1, 0, 0, 1)
        assert(contextPixels:getRender(TextureRender()) ~= nil, "its image made")
        contextPixels:setPixel(1, 1, 0, 0, 1, 1)
        contextPixels:apply()
    )lua"), "");
    GpuEnvironment::drawFrames(2);
    Texture* texture = luabridge::getGlobal(L, "contextPixels").unsafe_cast<Texture*>();
    ASSERT_NE(texture, nullptr);
    TextureRender* before = texture->getRender();
    ASSERT_NE(before, nullptr);
    ASSERT_TRUE(before->isDynamicMap()) << "the write went up through a stream image";
    // rows top first: the top row is (0, 1), (1, 1)
    const std::vector<uint8_t> written = {255, 0, 0, 255, 0, 0, 255, 255, 255, 0, 0, 255, 255, 0, 0, 255};
    std::vector<uint8_t> bytes;
    ASSERT_TRUE(readTextureRaw(*before, 2, 2, ColorFormat::RGBA, bytes));
    EXPECT_EQ(bytes, written) << "before the view loss";

    loseTheView();
    TextureRender* after = texture->getRender();
    ASSERT_NE(after, nullptr) << "the texture's image made again after the loss";
    SystemRender::commitQueue();
    SystemRender::executeQueue();
    ASSERT_TRUE(after->isCreated());
    ASSERT_TRUE(readTextureRaw(*after, 2, 2, ColorFormat::RGBA, bytes));
    EXPECT_EQ(bytes, written) << "the image made after the view loss holds the written pixels";

    ASSERT_TRUE(shown.settle());
    ASSERT_EQ(runContextLua(L, "contextPixels:setPixel(0, 0, 0, 1, 0, 1) contextPixels:apply()"), "");
    GpuEnvironment::drawFrames(2);
    TextureRender* applied = texture->getRender();
    ASSERT_NE(applied, nullptr);
    EXPECT_TRUE(applied->isDynamicMap()) << "the apply() after the loss went up through a stream image of the new context";
    ASSERT_TRUE(readTextureRaw(*applied, 2, 2, ColorFormat::RGBA, bytes));
    const std::vector<uint8_t> rewritten = {255, 0, 0, 255, 0, 0, 255, 255, 0, 255, 0, 255, 255, 0, 0, 255};
    EXPECT_EQ(bytes, rewritten) << "the apply() after the view loss";
    EXPECT_TRUE(log.errors().empty()) << log.describeErrors();
}

// A variant of a library or project shader asked for before a view loss and again after it (a
// ShaderVariantCollection a loading screen keeps, any holder of a ShaderKey): the custom shader its
// key names is the same one, so it is not looked for as an unnamed custom shader ("Custom shader
// project or path is unavailable"). The arcade port's resume logged that for its b_xray warm-up entry
// (MESH Ult+Nor+Ski, "mesh_UltNorSki" once the name was gone)
TEST(GpuContextGpu, AShaderVariantAskedForAcrossAViewLossNamesTheSameShader){
    JASPER_REQUIRE_GPU();
    LogCapture log;
    ShaderVariantCollection variants;
    ASSERT_TRUE(variants.add("mesh:Ult,Nor,Ski", "library:unlit"));
    const ShaderKey key = variants.getVariants().front();
    const uint16_t customId = ShaderPool::getCustomIdFromKey(key);
    ASSERT_NE(customId, 0u);
    const ShaderType type = ShaderPool::getShaderTypeFromKey(key);
    const uint64_t properties = ShaderPool::getPropertiesFromKey(key);
    const std::string before = ShaderPool::getShaderStr(type, properties, customId);
    GpuEnvironment::runFrames([&variants](){ return variants.warmUp(); }, 6000);

    loseTheView();
    EXPECT_EQ(ShaderPool::getCustomShaderName(customId), "library:unlit") << "the view loss forgot which shader the variant's key names";
    EXPECT_EQ(ShaderPool::getShaderStr(type, properties, customId), before);
    ASSERT_TRUE(GpuEnvironment::runFrames([&variants](){ return variants.warmUp(); }, 6000));
    EXPECT_EQ(unavailableCustomShaderErrors(log), 0u) << log.describeErrors();
}

// The arcade port's resume, in its warm-up list's shape: two custom shaders' entries first (theirs
// were project shaders; library ones here, which a test can compile), then two built-in keys
// (BLIT, HTMLUI_POST 0x80). The view goes (Engine::clearPools), the list is replayed when it
// comes back, and Android's onTrimMemory of the backgrounded app (Device: a low-memory warning,
// Engine::clearUnusedPools) is answered in the first frame back, after the replay's first step,
// while it waits for its second entry. Every entry still
// resolves to its shader: none is asked for as an unnamed custom shader ("mesh_..."), none fails
TEST(GpuContextGpu, TheWarmUpReplayedOnAResumeResolvesEveryEntryAsBefore){
    JASPER_REQUIRE_GPU();
    LogCapture log;
    struct Restore {
        bool async = ShaderPool::isAsyncCompilation();
        ~Restore(){
            ShaderPool::setAsyncCompilation(async);
            ShaderWarmup::end();
            ShaderWarmup::clear();
        }
    } restore;
    // one runtime compile a frame on the main thread: the replay waits for its later entries
    ShaderPool::setAsyncCompilation(false);
    const std::vector<std::pair<ShaderKey, std::string>> entries = {
        {ShaderPool::getShaderKey(ShaderType::MESH, 0), "library:unlit"},
        {ShaderPool::getShaderKey(ShaderType::MESH, 0), "library:toon"},
        {ShaderPool::getShaderKey(ShaderType::BLIT, 0), ""},
        {ShaderPool::getShaderKey(ShaderType::HTMLUI_POST, 0x80), ""}};
    // compiled now, not read from an earlier run's cache
    auto forgetCompiled = [&entries](){
        std::error_code ec;
        for (const auto& [key, custom] : entries){
            const std::string name = ShaderPool::getShaderStr(ShaderPool::getShaderTypeFromKey(key), ShaderPool::getPropertiesFromKey(key),
                                                              ShaderPool::registerCustomShader(custom));
            for (const auto& file : std::filesystem::directory_iterator(RuntimeShaderCompiler::getCacheDirectory(), ec)){
                if (file.path().filename().string().rfind(name + "_", 0) == 0)
                    std::filesystem::remove(file.path(), ec);
            }
            ShaderPool::remove(ShaderPool::getShaderTypeFromKey(key), ShaderPool::getPropertiesFromKey(key), ShaderPool::registerCustomShader(custom));
        }
    };
    std::string error;
    ASSERT_TRUE(ShaderWarmup::loadFromString(warmupList(entries), &error)) << error;
    forgetCompiled();
    ShaderWarmup::begin();
    ASSERT_TRUE(warmUpToTheEnd());
    ASSERT_TRUE(log.contains("[gpu] warm-up done 4/4")) << log.describeErrors();

    // backgrounded: the view goes and onTrimMemory is reported; the first frame back replays a step
    // of the list, then answers the warning (Engine::runFrame: updateGpuCreation, then Device::update)
    loseTheView();
    Device::reportLowMemory();
    forgetCompiled();
    ShaderWarmup::begin();
    ASSERT_TRUE(warmUpToTheEnd());
    size_t settled = 0;
    for (const auto& entry : log.entries())
        settled += entry.message.find("[gpu] warm-up done 4/4") != std::string::npos ? 1 : 0;
    EXPECT_EQ(settled, 2u) << "the replay on the resume settled every entry ready";
    EXPECT_EQ(unavailableCustomShaderErrors(log), 0u) << log.describeErrors();
}

// A warm-up entry that fails (a shader the build cannot make) is reported failed, by name, and not
// counted as warmed up
TEST(GpuContextGpu, AWarmUpEntryThatFailsIsReportedAndNotCountedDone){
    JASPER_REQUIRE_GPU();
    LogCapture log;
    std::string error;
    const ShaderKey missing = ShaderPool::getShaderKey(ShaderType::MESH, 0, ShaderPool::registerCustomShader("library:no_such_shader"));
    ASSERT_TRUE(ShaderWarmup::loadFromString(warmupList({{ShaderPool::getShaderKey(ShaderType::MESH, 0), ""},
                                                         {ShaderPool::getShaderKey(ShaderType::MESH, 0), "library:no_such_shader"}}), &error)) << error;
    ShaderWarmup::begin();
    ASSERT_TRUE(warmUpToTheEnd());
    EXPECT_FALSE(log.contains("[gpu] warm-up done 2/2")) << "a failed entry counted as warmed up";
    const std::string name = ShaderPool::getShaderStr(ShaderType::MESH, 0, ShaderPool::getCustomIdFromKey(missing));
    EXPECT_TRUE(log.contains("[gpu] warm-up done 1/2, 1 failed: " + name)) << log.describeErrors();
    ShaderWarmup::end();
    ShaderWarmup::clear();
}

// A process that exits through exit() while its frames are still on the GPU, without the engine's
// shutdown (an iOS game's XCTest host ends so, as a game calling exit() would): the exit handlers end
// sokol's state with command buffers in flight. Before: on Metal it released the in-flight semaphore
// with counts taken and libdispatch trapped (SIGTRAP in _dispatch_semaphore_dispose, sokol PATCHES.md
// "An exit without sg_shutdown on Metal"). And where the shader creation has a worker thread (Vulkan's
// thread mode; GL's worker mode, forced here on a software GL), the exit destroyed the creation state's
// condition variable under the parked worker, and glibc's destroy waited for it: the exit hung. In a child
// process, as the game's test host; every child is bounded: a hang at exit is a failure, never a stuck run
TEST(GpuContextGpu, AnExitWithFramesOnTheGpuAndNoShutdownEndsCleanly){
    GTEST_FLAG_SET(death_test_style, "threadsafe");
    EXPECT_EXIT({
        std::thread([]{
            std::this_thread::sleep_for(std::chrono::seconds(60));
            std::fprintf(stderr, "the exit did not end within 60 s\n");
            std::_Exit(124);
        }).detach();
        const GraphicBackend backend = Engine::getGraphicBackend();
        const bool gl = backend == GraphicBackend::GLCORE || backend == GraphicBackend::GLES3;
        if (gl){
            // the creation's worker context, which a software GL's quirk otherwise keeps off (the child's
            // frames are clears: no program the worker draws)
            setChildEnv("JASPER_ASYNC_SHADERS", "worker");
            setChildEnv("JASPERENGINE_GPU_QUIRKS", "gl_no_worker_context:off");
        }
        if (!::jasperengine::test::GpuEnvironment::ensure())
            std::exit(2);
        // the creation worker this test parks (Metal creates through its own handlers: none there)
        const GpuCreationMode mode = SystemRender::getGpuCreationStats().mode;
        if (gl && mode != GpuCreationMode::GlWorker)
            std::exit(4);
        if (backend == GraphicBackend::VULKAN && mode != GpuCreationMode::Thread)
            std::exit(5);
        FramebufferRender target;
        FramebufferDesc desc;
        desc.width = 1024;
        desc.height = 1024;
        desc.color = ColorFormat::RGBA;
        desc.depth = DepthStencilFormat::NONE;
        desc.label = "gpu-context-exit-test";
        if (!target.createFramebuffer(desc))
            std::exit(3);
        SystemRender::commit();
        // frames the GPU is still drawing when exit() runs
        for (int frame = 0; frame < 3; frame++){
            for (int pass = 0; pass < 32; pass++){
                CameraRender clear;
                clear.setColorActions(LoadAction::CLEAR, StoreAction::STORE, Vector4((float)pass / 32.0f, 0.5f, 0.25f, 1.0f));
                clear.startRenderPass(&target);
                clear.endRenderPass();
            }
            SystemRender::commit();
        }
        std::exit(0);
    }, ::testing::ExitedWithCode(0), "");
}

} // namespace GpuContextGpuTest_cpp
