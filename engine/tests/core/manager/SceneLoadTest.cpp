// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT
//
// A scene load's bookkeeping (#1137): SceneManager waits for the objects of the stack it loads
// while anything makes progress, then shows the scenes and says what is still loading. A phone's
// cold start makes shaders and pipelines for seconds before an object finishes: that is progress,
// a stuck builder is not. A scene left while it loads is not reported, and the decodes it started
// serve the scene loaded next. The frames are stepped as the engine runs them (applyPendingLoad,
// updateLoading). Advance the load clock between frames, or during a pause without a frame.

#include "Engine.h"
#include "Scene.h"
#include "System.h"
#include "component/PointsComponent.h"
#include "jobs/JobSystem.h"
#include "jobs/detail/Scheduler.h"
#include "manager/SceneManager.h"
#include "pool/ShaderPool.h"
#include "pool/TextureDataPool.h"
#include "subsystem/AudioSystem.h"
#include "subsystem/RenderSystem.h"
#include "texture/Texture.h"
#include "texture/TextureData.h"
#include "thread/ResourceProgress.h"

#include "LogCapture.h"
#include "TextureLoadTestAccess.h"
#include "support/AsyncReceipts.h"
#include "support/JobsTestUtil.h"
#include "support/ManualClock.h"

#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <string>
#include <vector>

namespace SceneLoadTest_cpp {

using namespace jasperengine;
using namespace jasperengine::test;

namespace {

    // objects that load when the test says so: Points, which no frame of these tests loads
    void addPoints(Scene& scene, const std::string& name){
        const Entity entity = scene.createEntity();
        scene.setEntityName(entity, name);
        scene.addComponent<PointsComponent>(entity, PointsComponent());
    }

    void setAllLoaded(Scene& scene){
        auto points = scene.getComponentArray<PointsComponent>();
        for (int i = 0; i < points->size(); i++)
            points->getComponentFromIndex(i).loaded = true;
    }

    // what SceneManager counts of a scene: its renderers' loads and its Audio Sources
    size_t loadTotal(Scene& scene){
        size_t loaded = 0;
        size_t total = 0;
        size_t audioTotal = 0;
        scene.getSystem<RenderSystem>()->getLoadCount(loaded, total);
        scene.getSystem<AudioSystem>()->getLoadCount(loaded, audioTotal);
        return total + audioTotal;
    }

    std::vector<std::string> stillLoadingLines(const LogCapture& log){
        std::vector<std::string> lines;
        for (const TestSystem::LogEntry& entry : log.entries(D_LOG_WARN, "objects still loading"))
            lines.push_back(entry.message);
        return lines;
    }

    class SceneLoad : public ::testing::Test {
    protected:
        Scene placeholder;
        Scene left;
        Scene next;
        double now = 1.0;

        void loadFrame(double elapsed = 0.0){
            SceneManager::applyPendingLoad();
            now += elapsed;
            SceneManager::updateLoading();
        }

        void SetUp() override{
            sceneLoadSeconds = &now;
            SceneManager::clearAll();
            // a scene runs: a loadScene applies at the next frame, as in a game
            Engine::setScene(&placeholder);
            SceneManager::registerScene(57801, "SceneLoadLeft", [this](){
                SceneManager::setScenePtr(57801, &left);
                Engine::setScene(&left);
            }, {57801});
            SceneManager::registerScene(57802, "SceneLoadNext", [this](){
                SceneManager::setScenePtr(57802, &next);
                Engine::setScene(&next);
            }, {57802});
        }

        void TearDown() override{
            ShaderPool::setShaderBuilder(nullptr);
            Engine::removeAllScenes();
            SceneManager::clearAll();
            sceneLoadSeconds = nullptr;
        }
    };

    // the app paused and back, as a platform does it (onPause; onResume with the focus)
    struct AppPause {
        bool paused = false;
        void pause(){
            Engine::systemPause();
            paused = true;
        }
        void resume(){
            Engine::systemResume();
            Engine::systemFocusChanged(true);
            Engine::systemFocus(true);
            paused = false;
        }
        ~AppPause(){
            if (paused)
                resume();
        }
    };

    // The pool keeps generators for a reload. Capture only the state they own together.
    struct GatedImages {
        static constexpr int SIDE = 256;
        struct State {
            jobs::Event started, released;
            std::atomic<int> made{0};
        };
        std::shared_ptr<State> state = std::make_shared<State>();
        std::vector<std::string> ids;

        ~GatedImages(){
            release();
            for (const std::string& id : ids)
                TextureDataPool::remove(id);
        }
        void add(const std::string& id, int side = SIDE){
            ids.push_back(id);
            TextureDataPool::setGenerator(id, [state = state, side]() -> TextureData {
                state->started.set();
                state->released.wait();
                state->made++;
                unsigned char* pixels = static_cast<unsigned char*>(std::malloc((size_t)side * side * 4));
                if (!pixels)
                    return TextureData();
                if (side == 1)
                    pixels[0] = pixels[1] = pixels[2] = pixels[3] = 255;
                // not owned: the pool's copy owns the pixels
                return TextureData(side, side, side * side * 4, ColorFormat::RGBA, 4, pixels);
            });
        }
        void release(){ state->released.set(); }
        int madeCount() const { return state->made.load(); }
        bool anyLoading() const{
            for (const std::string& id : ids)
                if (TextureDataPool::isLoading(id))
                    return true;
            return false;
        }
    };
}

// #1137: shaders and pipelines being made (a cold start on a phone) keep the load waiting although
// no object finishes; once that work stops moving, the load gives up after the Loading Timeout,
// and says the objects are still loading (not lost), which ones, and what to raise
TEST_F(SceneLoad, ShaderWorkKeepsTheLoadWaitingUntilItStopsMoving){
    addPoints(left, "Rock");
    addPoints(left, "Tree");
    SceneManager::setLoadingTimeout(0.1f);
    size_t building = 100000;
    ShaderPool::setShaderBuilder([](ShaderKey){ return ShaderBuildResult(); }, [&building](){ return building; });

    LogCapture log;
    ASSERT_TRUE(SceneManager::loadScene("SceneLoadLeft"));
    loadFrame();
    // ten times the timeout, a variant made before every frame
    for (int i = 0; i < 10; i++){
        building--;
        loadFrame(SceneManager::getLoadingTimeout());
    }
    EXPECT_TRUE(SceneManager::isLoading()) << "declared loaded while its shaders were being made";
    EXPECT_TRUE(stillLoadingLines(log).empty());

    // the builder stuck: nothing moves, so the load gives up after the timeout all the same
    loadFrame(SceneManager::getLoadingTimeout());
    ASSERT_FALSE(SceneManager::isLoading()) << "a builder that never finishes held the load";
    const std::vector<std::string> lines = stillLoadingLines(log);
    ASSERT_EQ(lines.size(), 1u);
    // (a scene counts loads of its own besides its objects': all of them loaded here)
    EXPECT_EQ(lines[0], "SceneManager: 'SceneLoadLeft' shown with 2 of " + std::to_string(loadTotal(left)) +
                        " objects still loading (no progress for 0.1 s); they finish in the background (raise Project Settings > "
                        "Player > Loading Timeout to wait longer): Rock (points), Tree (points)");
    EXPECT_TRUE(SceneManager::isLoadComplete());
}

// #1137 (the reporter's capture): a permission dialog over an Android app pauses it (onPause) while
// it still draws; a paused app does not update its scenes, where their objects load, so its load
// waits for the resume instead of being declared done 5 s into the dialog. Back after a pause with
// no frame at all (backgrounded), the timeout counts from the resume, not from before the pause. Then
// its objects finish and it completes without a line
TEST_F(SceneLoad, ALoadWaitsWhileTheAppIsPaused){
    addPoints(left, "Rock");
    SceneManager::setLoadingTimeout(0.3f);
    AppPause app;

    LogCapture log;
    ASSERT_TRUE(SceneManager::loadScene("SceneLoadLeft"));
    loadFrame();
    ASSERT_TRUE(SceneManager::isLoading());

    // paused, drawing: five times the timeout
    app.pause();
    for (int i = 0; i < 5; i++)
        loadFrame(SceneManager::getLoadingTimeout());
    EXPECT_TRUE(SceneManager::isLoading()) << "declared loaded while the app was paused";
    app.resume();
    // paused without a frame for twice the timeout, then the first frame back
    app.pause();
    now += 0.6;
    app.resume();
    loadFrame();
    EXPECT_TRUE(SceneManager::isLoading()) << "the first frame back timed the pause";
    EXPECT_TRUE(stillLoadingLines(log).empty()) << stillLoadingLines(log).front();

    setAllLoaded(left);
    loadFrame();
    ASSERT_FALSE(SceneManager::isLoading());
    EXPECT_TRUE(stillLoadingLines(log).empty());
}

// #1137: dialogs coming and going (each resume shorter than the timeout) do not end the load early,
// and an app back for good whose load really stalls gives up a timeout after its last resume
TEST_F(SceneLoad, AStalledLoadOfAnAppPausedOnAndOffGivesUpATimeoutAfterTheResume){
    addPoints(left, "Rock");
    SceneManager::setLoadingTimeout(0.3f);
    AppPause app;

    LogCapture log;
    ASSERT_TRUE(SceneManager::loadScene("SceneLoadLeft"));
    loadFrame();
    double lastResume = 0;
    for (int i = 0; i < 10; i++){
        app.pause();
        loadFrame();
        now += 0.1;
        lastResume = now;
        app.resume();
        loadFrame();
        loadFrame(0.1);
        EXPECT_TRUE(SceneManager::isLoading());
    }
    EXPECT_TRUE(SceneManager::isLoading()) << "a resume shorter than the timeout ended the load";
    EXPECT_TRUE(stillLoadingLines(log).empty()) << stillLoadingLines(log).front();

    now = lastResume + 0.299;
    loadFrame();
    EXPECT_TRUE(SceneManager::isLoading()) << "gave up before a timeout had passed since the resume";
    now = lastResume + SceneManager::getLoadingTimeout();
    loadFrame();
    ASSERT_FALSE(SceneManager::isLoading()) << "a stalled load held by its pauses for good";
    EXPECT_EQ(stillLoadingLines(log).size(), 1u);
}

// A held simulation (a tool's hold: MCP auto_pause, a player's replay case waiting for its scene)
// keeps the timer: what waits on the load's end under the hold still gets it
TEST_F(SceneLoad, AHeldSimulationKeepsTheTimeout){
    addPoints(left, "Rock");
    SceneManager::setLoadingTimeout(0.1f);
    struct Release {
        ~Release(){ Engine::setSimulationHeld(false); }
    } release;

    LogCapture log;
    ASSERT_TRUE(SceneManager::loadScene("SceneLoadLeft"));
    Engine::setSimulationHeld(true);
    loadFrame();
    loadFrame(SceneManager::getLoadingTimeout());
    EXPECT_FALSE(SceneManager::isLoading());
    EXPECT_EQ(stillLoadingLines(log).size(), 1u);
}

// #1137: a scene the game leaves while it loads is not reported (the count is the current stack's),
// the scene loaded instead ends its own load, and the left one loads completely when loaded again
TEST_F(SceneLoad, ASceneLeftWhileLoadingIsNotReported){
    addPoints(left, "Rock");
    addPoints(next, "Coin");
    SceneManager::setLoadingTimeout(600.0f);

    LogCapture log;
    ASSERT_TRUE(SceneManager::loadScene("SceneLoadLeft"));
    loadFrame();
    ASSERT_EQ(SceneManager::getCurrentSceneId(), 57801u);
    ASSERT_TRUE(SceneManager::isLoading());

    // left before its objects loaded, for a scene whose objects are ready; from here a load that
    // does not move gives up at once, so a left scene still counted would be reported in this frame
    ASSERT_TRUE(SceneManager::loadScene("SceneLoadNext"));
    setAllLoaded(next);
    SceneManager::setLoadingTimeout(0.0f);
    loadFrame();
    ASSERT_EQ(SceneManager::getCurrentSceneId(), 57802u);
    EXPECT_TRUE(SceneManager::isLoadComplete());
    EXPECT_TRUE(stillLoadingLines(log).empty()) << stillLoadingLines(log).front();

    // loaded again: its objects finish, and it is complete without a line
    SceneManager::setLoadingTimeout(600.0f);
    ASSERT_TRUE(SceneManager::loadScene("SceneLoadLeft"));
    loadFrame();
    ASSERT_EQ(SceneManager::getCurrentSceneId(), 57801u);
    EXPECT_TRUE(SceneManager::isLoading());
    setAllLoaded(left);
    loadFrame();
    ASSERT_FALSE(SceneManager::isLoading());
    EXPECT_TRUE(stillLoadingLines(log).empty());
}

// #1137: a texture both scenes use, whose decode the left scene started: the scene's Texture goes
// with it, the decode does not, and the next scene's Texture of that image takes it (made once)
TEST(SceneLoadTextures, ADecodeTheLeftSceneStartedServesTheNextScene){
    const std::string id = "scene-load-1137-shared";
    GatedImages held;
    held.add(id, 1);

    Texture leftTexture;
    leftTexture.setId(id);
    ASSERT_EQ(leftTexture.load().state, ResourceLoadState::Loading);
    // its scene goes, as the factory of the next one deletes it
    leftTexture.destroy();
    EXPECT_TRUE(TextureDataPool::isLoading(id)) << "the decode goes on";

    Texture nextTexture;
    nextTexture.setId(id);
    EXPECT_EQ(nextTexture.load().state, ResourceLoadState::Loading);
    held.release();
    TextureLoadTestAccess::wait(id);
    EXPECT_EQ(nextTexture.load().state, ResourceLoadState::Finished);
    EXPECT_EQ(held.madeCount(), 1) << "the left scene's decode, not a second one";

    nextTexture.destroy();
}

// A scene left while it loads (found with #1137): the textures only it was loading stop once the
// next scenes have run their first update, each asking for the ones it loads. 24 images of 256 KB
// the left scene had asked for; the last two the next scene's and the persistent scene's too; the
// left scene's objects go, but ten of its Textures live on (a script holds one, an inactive object
// is activated later), asking for nothing in that update. Before (#1137's branch): every image was
// decoded after the switch and kept, pixels and all, until asked for again. Now the stop does not
// wait for the decodes running then: they end on their worker and their pixels go with the pool's
// next frames; the queued ones never run; the shared two load once; each stopped image a Texture
// asks for later loads again, one decode, reporting "loading" in between
TEST_F(SceneLoad, ALeftScenesDecodesStopAfterTheNextScenesFirstUpdate){
    constexpr int LEFT = 24;
    constexpr int KEPT_ALIVE_FROM = 12;
    // One running decode and a full queue, independently of the machine's worker count.
    testsupport::SingleBackgroundSlot background;
    GatedImages images;
    for (int i = 0; i < LEFT; i++)
        images.add("scene-load-left-" + std::to_string(i));
    const std::string shared = images.ids[LEFT - 2];
    const std::string persistent = images.ids[LEFT - 1];

    ASSERT_TRUE(SceneManager::loadScene("SceneLoadLeft"));
    loadFrame();
    // Only the first image can signal started before we queue the remaining 23.
    std::vector<Texture> leftTextures(LEFT);
    for (int i = 0; i < LEFT; i++){
        leftTextures[(size_t)i].setId(images.ids[(size_t)i]);
        ASSERT_EQ(leftTextures[(size_t)i].load().state, ResourceLoadState::Loading);
        if (i == 0){
            ASSERT_TRUE(images.state->started.waitFor(30000));
        }
    }
    const auto running = TextureLoadTestAccess::pending(images.ids.front());
    ASSERT_TRUE(running);
    ASSERT_EQ(running.status(), jobs::TaskStatus::Running);
    // the factory deletes the left scene's objects; the others live on
    for (int i = 0; i < KEPT_ALIVE_FROM; i++)
        leftTextures[(size_t)i].destroy();

    ASSERT_TRUE(SceneManager::loadScene("SceneLoadNext"));
    SceneManager::applyPendingLoad();
    // the first update: the next scene and the persistent one ask for theirs
    Texture nextShared;
    nextShared.setId(shared);
    nextShared.load();
    Texture persistentTexture;
    persistentTexture.setId(persistent);
    persistentTexture.load();
    // A wait on an unfinished job would deadlock the switch. Release the worker at
    // the wait itself, only on the switching thread, so even the failure path returns.
    double stopMs;
    {
        static thread_local jobs::Event* releaseOnWait = nullptr;
        static std::atomic<void (*)(jobs::WaitKind)> previousWait{nullptr};
        struct Restore {
            jobs::ProfilerHooks previous;
            ~Restore(){
                releaseOnWait = nullptr;
                jobs::setProfilerHooks(previous);
            }
        } restore;
        if (const auto* installed = jobs::detail::hooks())
            restore.previous = *installed;
        auto hooks = restore.previous;
        previousWait.store(hooks.onWaitBegin);
        releaseOnWait = &images.state->released;
        hooks.onWaitBegin = [](jobs::WaitKind kind){
            if (releaseOnWait && kind == jobs::WaitKind::Task)
                releaseOnWait->set();
            if (auto forward = previousWait.load())
                forward(kind);
        };
        jobs::setProfilerHooks(hooks);
        const auto stopStart = std::chrono::steady_clock::now();
        SceneManager::updateLoading();
        stopMs = testsupport::elapsedMs(stopStart);
    }
    EXPECT_FALSE(images.state->released.isSet()) << "the stop waited for the running decode";
    EXPECT_FALSE(running.isReady());
    const size_t stopping = TextureLoadTestAccess::stoppingCount();
    bool leftLoading = false;
    for (int i = 0; i < LEFT - 2; i++)
        leftLoading = leftLoading || TextureDataPool::isLoading(images.ids[(size_t)i]);
    images.release();
    EXPECT_EQ(stopping, 1u) << "the running decode stopped, ending on its worker";
    EXPECT_FALSE(leftLoading) << "a stopped image still counted as loading";

    // they end on their workers; the pool's next frames let their pixels go, nobody asking
    background.drain(jobs::GateClass::Heavy);
    TextureDataPool::update();
    EXPECT_EQ(TextureLoadTestAccess::stoppingCount(), 0u);
    EXPECT_EQ(nextShared.load().state, ResourceLoadState::Finished);
    EXPECT_EQ(persistentTexture.load().state, ResourceLoadState::Finished);
    ASSERT_FALSE(images.anyLoading());
    // 120 frames later: what was kept stays kept
    for (int i = 0; i < 120; i++){
        TextureDataPool::update();
        loadFrame();
    }
    const int made = images.madeCount();

    // asked for later: a fresh Texture of a gone object's image, and the Textures that lived on
    std::vector<Texture> fresh((size_t)KEPT_ALIVE_FROM);
    std::vector<Texture*> late;
    for (int i = 0; i < KEPT_ALIVE_FROM; i++){
        fresh[(size_t)i].setId(images.ids[(size_t)i]);
        late.push_back(&fresh[(size_t)i]);
    }
    for (int i = KEPT_ALIVE_FROM; i < LEFT - 2; i++)
        late.push_back(&leftTextures[(size_t)i]);
    int kept = 0;
    for (Texture* texture : late){
        const ResourceLoadState state = texture->load().state;
        if (state == ResourceLoadState::Finished)
            kept++;
        else
            EXPECT_EQ(state, ResourceLoadState::Loading) << texture->getId() << ": a stopped image reports loading until it loads";
    }
    std::printf("[measure] left scene: %d images asked, %d decoding at the switch, stop took %.1f ms; decoded after it: %d "
                "(2 of them wanted); kept for nobody after 120 frames: %d (%d KB)\n", LEFT, 1, stopMs, made, kept,
                kept * GatedImages::SIDE * GatedImages::SIDE * 4 / 1024);
    EXPECT_EQ(made, 1 + 2) << "decoded for nobody: " << made - 3 << " of the queued";
    EXPECT_EQ(kept, 0) << "kept for nobody, pixels and all";
    background.drain(jobs::GateClass::Heavy);
    for (Texture* texture : late)
        EXPECT_EQ(texture->load().state, ResourceLoadState::Finished) << texture->getId() << ": a stopped image loads again when asked for";
    EXPECT_EQ(images.madeCount() - made, LEFT - 2 - kept) << "one decode again for each stopped image asked for";

    for (Texture* texture : late)
        texture->destroy();
    nextShared.destroy();
    persistentTexture.destroy();
    EXPECT_FALSE(images.anyLoading());
    EXPECT_EQ(TextureLoadTestAccess::stoppingCount(), 0u);
}

// The stop waits for a frame that updates the scenes: a switch applied while the app is paused
// (no scene asks for anything then) stops nothing until the first update after the resume, in which
// the next scene still asks for the image it shares with the left one
TEST_F(SceneLoad, ALeftScenesDecodesStopOnlyAfterAnUpdatingFrame){
    const std::string leftOnly = "scene-load-paused-left";
    const std::string shared = "scene-load-paused-shared";
    GatedImages images;
    images.add(leftOnly, 1);
    images.add(shared, 1);
    images.release();
    AppPause app;
    ASSERT_TRUE(SceneManager::loadScene("SceneLoadLeft"));
    loadFrame();
    {
        Texture leftA;
        leftA.setId(leftOnly);
        leftA.load();
        Texture leftB;
        leftB.setId(shared);
        leftB.load();
        leftA.destroy();
        leftB.destroy();
    }
    TextureLoadTestAccess::wait(leftOnly);
    TextureLoadTestAccess::wait(shared);
    ASSERT_FALSE(images.anyLoading());
    ASSERT_EQ(images.madeCount(), 2);

    app.pause();
    ASSERT_TRUE(SceneManager::loadScene("SceneLoadNext"));
    loadFrame();
    // Discard any stopped builds before the shared texture can reclaim them, masking a premature stop.
    TextureDataPool::update();
    app.resume();
    // the first update after the resume
    Texture nextShared;
    nextShared.setId(shared);
    EXPECT_EQ(nextShared.load().state, ResourceLoadState::Finished) << "the shared image stopped on a paused frame";
    EXPECT_EQ(images.madeCount(), 2);
    SceneManager::updateLoading();
    // frames on
    for (int i = 0; i < 3; i++){
        TextureDataPool::update();
        loadFrame();
    }

    Texture late;
    late.setId(leftOnly);
    ASSERT_EQ(late.load().state, ResourceLoadState::Loading);
    TextureLoadTestAccess::wait(leftOnly);
    EXPECT_EQ(late.load().state, ResourceLoadState::Finished);
    EXPECT_EQ(images.madeCount(), 3) << "the left scene's own image was let go, and made again when asked for";

    late.destroy();
    nextShared.destroy();
}

// A preload of the next scene (SceneManager.preloadScene) asks for its images every frame
// (updatePreloads, before the stop): one still decoding at the switch is not stopped, and the next
// scene uses it without a second decode
TEST_F(SceneLoad, APreloadOfTheNextSceneSurvivesTheSwitch){
    GatedImages images;
    images.add("scene-load-preloaded");
    const std::string id = images.ids[0];
    SceneManager::registerScene(57803, "SceneLoadPreloaded", [this](){
        SceneManager::setScenePtr(57803, &next);
        Engine::setScene(&next);
    }, nullptr, {57803}, [id](){
        SceneResources resources;
        Texture texture;
        texture.setId(id);
        resources.textures.push_back(texture);
        return resources;
    });

    ASSERT_TRUE(SceneManager::loadScene("SceneLoadLeft"));
    loadFrame();
    ASSERT_TRUE(SceneManager::preloadScene("SceneLoadPreloaded"));
    // the preload starts and its decode runs, held at the gate
    SceneManager::updateLoading();
    ASSERT_TRUE(images.state->started.waitFor(10000));

    ASSERT_TRUE(SceneManager::loadScene("SceneLoadPreloaded"));
    SceneManager::applyPendingLoad();
    SceneManager::updateLoading();
    EXPECT_TRUE(TextureDataPool::isLoading(id)) << "the preload's decode was stopped";
    images.release();

    Texture used;
    used.setId(id);
    TextureLoadTestAccess::wait(id);
    EXPECT_EQ(used.load().state, ResourceLoadState::Finished);
    EXPECT_EQ(images.madeCount(), 1) << "decoded twice";

    // Let an async preload drop its last request while the scene still owns the pixels.
    SceneManager::cancelPreload("SceneLoadPreloaded");
    SceneManager::updateLoading();
    used.destroy();
    EXPECT_FALSE(images.anyLoading());
}

// A file's decode a switch stopped, still running when the same image is asked for again: the new
// build has a progress entry of its own, which the stopped build's end (its join completing, a
// cancelled read failing) does not take away. Else Engine's "a resource is still building" reads
// false while the new one runs, and a scene load waiting on it can be given up on early (#1137)
TEST_F(SceneLoad, ABuildStoppedByASwitchEndsOnlyItsOwnProgress){
    const std::string path = JASPER_TEST_REPO_DIR "/engine/tests/core/fixtures/particles/textures/spark.png";
    // the decodes of the file: the first waits for `first`, the next for `second`
    struct Gates {
        jobs::Event started, first, second;
        std::atomic<int> entered{0};
    };
    auto gates = std::make_shared<Gates>();
    struct Restore {
        std::shared_ptr<Gates> gates;
        const bool async = Engine::isAsyncLoading();
        ~Restore(){
            gates->first.set();
            gates->second.set();
            setTextureDecodeHook(nullptr);
            Engine::setAsyncLoading(async);
        }
    } restore{gates};
    Engine::setAsyncLoading(true);
    setTextureDecodeHook([gates](const std::string& decoded){
        if (decoded.find("spark.png") == std::string::npos)
            return;
        const bool first = gates->entered++ == 0;
        gates->started.set();
        (first ? gates->first : gates->second).wait();
    });
    auto sparkBuilding = [](){
        for (const ResourceBuildInfo& build : ResourceProgress::getAllActiveBuilds())
            if (build.name == "spark.png")
                return true;
        return false;
    };

    ASSERT_TRUE(SceneManager::loadScene("SceneLoadLeft"));
    loadFrame();
    Texture left;
    left.setPath(path);
    const std::string id = left.getId();
    // (another test may have loaded the file)
    TextureDataPool::remove(id);
    ASSERT_EQ(left.load().state, ResourceLoadState::Loading);
    ASSERT_TRUE(gates->started.waitFor(30000)) << "the decode never started";
    const auto stopped = TextureLoadTestAccess::pending(id);
    ASSERT_TRUE(stopped);
    left.destroy();

    ASSERT_TRUE(SceneManager::loadScene("SceneLoadNext"));
    SceneManager::applyPendingLoad();
    SceneManager::updateLoading();
    ASSERT_EQ(TextureLoadTestAccess::stoppingCount(), 1u) << "the running decode was not set aside";

    Texture again;
    again.setPath(path);
    ASSERT_EQ(again.load().state, ResourceLoadState::Loading);
    EXPECT_TRUE(sparkBuilding());

    // the stopped decode ends first
    gates->first.set();
    stopped.wait();
    TextureDataPool::update();
    ASSERT_EQ(TextureLoadTestAccess::stoppingCount(), 0u);
    EXPECT_TRUE(sparkBuilding()) << "the stopped build's end took the new build's progress entry";
    EXPECT_TRUE(TextureDataPool::isLoading(id));
    EXPECT_GT(TextureDataPool::getLoadingCount(), 0u);

    gates->second.set();
    TextureLoadTestAccess::wait(id);
    EXPECT_EQ(again.load().state, ResourceLoadState::Finished);
    EXPECT_FALSE(sparkBuilding()) << "the new build's entry outlived it";

    again.destroy();
    TextureDataPool::remove(id);
}

}  // namespace SceneLoadTest_cpp
