// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// Screen transitions on the CPU (S48 R12-R14, AC12): the mirror of transition.frag covers
// nothing at coverage 0 and everything in ink at 1, its rims are exactly `rim` art pixels wide
// along the whole edge, and the controller's phases (cover, hold, reveal, onCovered once, a new
// transition taking over from the coverage) run on the unscaled clock it is given.

#include "pixelart/ScreenTransition.h"

#include "Engine.h"
#include "Scene.h"
#include "component/CameraComponent.h"
#include "component/Transform.h"
#include "manager/SceneManager.h"
#include "subsystem/RenderSystem.h"
#include "script/LuaBinding.h"

#include "lua.hpp"

#include "LogCapture.h"

#include <gtest/gtest.h>

#include <string>
#include <vector>

// the tests in Pixel Art's namespace: a file-scope using-directive would reach the next source of a
// unity unit (docs/testing.md, Unity build)
namespace jasperengine::pixelart::ScreenTransitionTest_cpp {

namespace {

    const TransitionKind kAllKinds[] = {TransitionKind::IRIS, TransitionKind::BLINDS, TransitionKind::SLASH, TransitionKind::PIXEL_DISSOLVE,
                                        TransitionKind::CRT_OFF, TransitionKind::BURN_AWAY, TransitionKind::FADE};

    int countCells(const TransitionImage& image, uint8_t cell){
        int n = 0;
        for (uint8_t c : image.cells) n += c == cell ? 1 : 0;
        return n;
    }

}

TEST(ScreenTransitionCpu, CoverageZeroIsEmptyAndOneIsInk){
    for (TransitionKind kind : kAllKinds){
        for (TransitionPhase phase : {TransitionPhase::COVER, TransitionPhase::REVEAL}){
            TransitionOptions options;
            options.ink = Vector4(0.2f, 0.4f, 0.6f, 1.0f);
            TransitionImage image;
            ScreenTransition::evaluate(kind, options, 0.0f, phase, 80, 45, image);
            EXPECT_EQ(countCells(image, TransitionImage::UNCOVERED), 80 * 45) << transitionKindName(kind);
            for (const Rgba8& c : image.colors) ASSERT_EQ(c.a, 0) << transitionKindName(kind);

            ScreenTransition::evaluate(kind, options, 1.0f, phase, 80, 45, image);
            EXPECT_EQ(countCells(image, TransitionImage::INK), 80 * 45) << transitionKindName(kind);
            const Rgba8 ink{51, 102, 153, 255};
            for (const Rgba8& c : image.colors) ASSERT_EQ(c, ink) << transitionKindName(kind);
        }
    }
}

TEST(ScreenTransitionCpu, CoverageGrowsWithProgress){
    for (TransitionKind kind : kAllKinds){
        TransitionOptions options;
        int last = -1;
        for (float c : {0.1f, 0.25f, 0.5f, 0.75f, 0.9f}){
            TransitionImage image;
            ScreenTransition::evaluate(kind, options, c, TransitionPhase::COVER, 96, 54, image);
            const int covered = 96 * 54 - countCells(image, TransitionImage::UNCOVERED) - countCells(image, TransitionImage::LIGHT);
            EXPECT_GE(covered, last) << transitionKindName(kind) << " at " << c;
            last = covered;
        }
        EXPECT_GT(last, 0) << transitionKindName(kind);
    }
}

// AC12: the rim is the same width (±0 art pixels) along the whole edge, at 3 progress values
// and two rim widths, for every kind with an edge
TEST(ScreenTransitionCpu, RimWidthIsConstant){
    struct Case { TransitionKind kind; IrisShape shape; bool vertical; };
    const Case cases[] = {
        {TransitionKind::IRIS, IrisShape::CIRCLE, false}, {TransitionKind::IRIS, IrisShape::DIAMOND, false},
        {TransitionKind::IRIS, IrisShape::SQUARE, false}, {TransitionKind::BLINDS, IrisShape::CIRCLE, false},
        {TransitionKind::BLINDS, IrisShape::CIRCLE, true}, {TransitionKind::SLASH, IrisShape::CIRCLE, false},
        {TransitionKind::BURN_AWAY, IrisShape::CIRCLE, false}, {TransitionKind::CRT_OFF, IrisShape::CIRCLE, false}};
    for (const Case& test : cases){
        for (int rim : {2, 3}){
            for (float c : {0.25f, 0.5f, 0.9f}){
                for (TransitionPhase phase : {TransitionPhase::COVER, TransitionPhase::REVEAL}){
                    TransitionOptions options;
                    options.rim = rim;
                    options.shape = test.shape;
                    options.vertical = test.vertical;
                    options.count = 6;
                    TransitionImage image;
                    ScreenTransition::evaluate(test.kind, options, c, phase, 160, 90, image);
                    const TransitionRimMeasure measure = ScreenTransition::measureRim(test.kind, image);
                    const std::string what = std::string(transitionKindName(test.kind)) + " " + irisShapeName(test.shape) +
                                             (test.vertical ? " vertical" : "") + " rim " + std::to_string(rim) + " at " + std::to_string(c);
                    if (test.kind == TransitionKind::CRT_OFF && c > 0.55f)
                        continue;   // the line and the dot have no uncovered side
                    // near the end the uncovered part may be thinner than the rim: no edge to measure
                    if (c < 0.75f) {
                        ASSERT_GT(measure.crossings, 0) << what;
                    }
                    if (measure.crossings == 0)
                        continue;
                    EXPECT_EQ(measure.minWidth, rim) << what << " at (" << measure.atX << ", " << measure.atY << ")";
                    EXPECT_EQ(measure.maxWidth, rim) << what << " at (" << measure.atX << ", " << measure.atY << ")";
                }
            }
        }
    }
}

TEST(ScreenTransitionCpu, RimTakesRampStepsWithoutBlending){
    TransitionOptions options;
    options.rampColors = {{10, 0, 0, 255}, {20, 0, 0, 255}, {30, 0, 0, 255}, {40, 0, 0, 255}};
    options.rim = 4;
    options.glow = 0.0f;
    TransitionImage image;
    ScreenTransition::evaluate(TransitionKind::SLASH, options, 0.5f, TransitionPhase::COVER, 120, 60, image);
    for (size_t i = 0; i < image.cells.size(); i++){
        if (image.cells[i] != TransitionImage::RIM) continue;
        // depth 1 is the hot (last) step, depth 4 the first
        EXPECT_EQ(image.colors[i].r, 50 - 10 * image.rimDepth[i]);
    }
    EXPECT_GT(countCells(image, TransitionImage::RIM), 0);
}

TEST(ScreenTransitionController, PlayCoversHoldsAndReveals){
    ScreenTransition::reset();
    int covered = 0;
    TransitionOptions options;
    options.ease = TransitionEase::LINEAR;
    const TransitionHandle handle = ScreenTransition::play(TransitionKind::IRIS, 1.0f, options, [&]{ covered++; });
    EXPECT_TRUE(ScreenTransition::isActive());
    EXPECT_FALSE(handle.isDone());
    EXPECT_EQ(ScreenTransition::getCoverage(), 0.0f);
    EXPECT_FALSE(ScreenTransition::needsDraw());    // coverage 0 draws nothing yet

    ScreenTransition::update(0.225);                // half the cover (45 %)
    EXPECT_NEAR(ScreenTransition::getCoverage(), 0.5f, 1e-4f);
    EXPECT_TRUE(ScreenTransition::needsDraw());
    ScreenTransition::update(0.225);
    EXPECT_EQ(ScreenTransition::getCoverage(), 1.0f);
    EXPECT_EQ(ScreenTransition::getPhase(), TransitionPhase::HOLD);
    EXPECT_EQ(covered, 1);
    ScreenTransition::update(0.05);
    EXPECT_EQ(ScreenTransition::getPhase(), TransitionPhase::HOLD);
    ScreenTransition::update(0.05);
    EXPECT_EQ(ScreenTransition::getPhase(), TransitionPhase::REVEAL);
    ScreenTransition::update(0.225);
    EXPECT_NEAR(ScreenTransition::getCoverage(), 0.5f, 1e-4f);
    ScreenTransition::update(0.3);
    EXPECT_EQ(ScreenTransition::getCoverage(), 0.0f);
    EXPECT_TRUE(handle.isDone());
    EXPECT_FALSE(ScreenTransition::isActive());
    EXPECT_FALSE(ScreenTransition::needsDraw());
    EXPECT_EQ(covered, 1);
}

TEST(ScreenTransitionController, ANewTransitionTakesOverFromTheCoverage){
    ScreenTransition::reset();
    TransitionOptions options;
    const TransitionHandle first = ScreenTransition::play(TransitionKind::BLINDS, 2.0f, options);
    ScreenTransition::update(0.5);
    const float coverage = ScreenTransition::getCoverage();
    ASSERT_GT(coverage, 0.1f);
    ASSERT_LT(coverage, 0.95f);
    const TransitionHandle second = ScreenTransition::cover(TransitionKind::FADE, 1.0f, options);
    EXPECT_TRUE(first.isDone());
    EXPECT_NEAR(ScreenTransition::getCoverage(), coverage, 1e-4f) << "no pop";
    ScreenTransition::update(1e-4);
    EXPECT_NEAR(ScreenTransition::getCoverage(), coverage, 2e-3f);
    ScreenTransition::update(1.0);
    EXPECT_TRUE(second.isDone());
    EXPECT_TRUE(ScreenTransition::isCovered());     // cover() holds until reveal()
    ScreenTransition::update(5.0);
    EXPECT_TRUE(ScreenTransition::isCovered());

    const TransitionHandle third = ScreenTransition::reveal(TransitionKind::FADE, 0.5f, options);
    EXPECT_EQ(ScreenTransition::getCoverage(), 1.0f);
    ScreenTransition::update(0.5);
    EXPECT_TRUE(third.isDone());
    EXPECT_FALSE(ScreenTransition::isActive());

    // a reveal with nothing running starts covered
    ScreenTransition::reveal(TransitionKind::IRIS, 0.5f, options);
    EXPECT_EQ(ScreenTransition::getCoverage(), 1.0f);
    ScreenTransition::stop();
    EXPECT_FALSE(ScreenTransition::isActive());
    EXPECT_FALSE(ScreenTransition::needsDraw());
}

TEST(ScreenTransitionController, OnCoveredMayStartAnother){
    ScreenTransition::reset();
    TransitionOptions options;
    TransitionHandle inner;
    ScreenTransition::play(TransitionKind::IRIS, 0.2f, options, [&]{
        inner = ScreenTransition::reveal(TransitionKind::SLASH, 0.4f, TransitionOptions());
    });
    ScreenTransition::update(0.2);
    ASSERT_TRUE(inner.isValid());
    EXPECT_EQ(ScreenTransition::getKind(), TransitionKind::SLASH);
    EXPECT_EQ(ScreenTransition::getPhase(), TransitionPhase::REVEAL);
    ScreenTransition::update(0.5);
    EXPECT_TRUE(inner.isDone());
    ScreenTransition::reset();
}

TEST(ScreenTransitionController, OnCoveredOutlivesTheCallingCoroutine){
    lua_State* L = LuaBinding::getLuaState();
    ASSERT_NE(L, nullptr);
    // Keep the thread alive on the first pass so a wrong-thread call fails deterministically
    // before exercising the same callback with its caller already collected.
    for (bool collect : {false, true}){
        ScreenTransition::reset();
        const int base = lua_gettop(L);
        const int rc = luaL_dostring(L, R"lua(
            local result = setmetatable({calls = 0}, {__mode = "v"})
            local thread = coroutine.create(function()
                Transition.cover("fade", 0.1, {onCovered = function()
                    result.calls = result.calls + 1
                    result.main = select(2, coroutine.running())
                end})
            end)
            assert(coroutine.resume(thread))
            result.thread = thread
            return result, thread
        )lua");
        if (rc != LUA_OK){
            const std::string error = LuaBinding::getLuaStackErrorString(L, -1);
            ScreenTransition::reset();
            lua_settop(L, base);
            FAIL() << error;
        }
        if (collect){
            lua_pop(L, 1);
            lua_gc(L, LUA_GCCOLLECT, 0);
        }
        lua_getfield(L, base + 1, "thread");
        EXPECT_EQ(lua_isnil(L, -1) != 0, collect);
        lua_pop(L, 1);
        ScreenTransition::update(0.2);
        ScreenTransition::update(0.2);
        ScreenTransition::reset();
        lua_getfield(L, base + 1, "calls");
        EXPECT_EQ(lua_tointeger(L, -1), 1);
        lua_getfield(L, base + 1, "main");
        const bool onMain = lua_toboolean(L, -1) != 0;
        lua_settop(L, base);
        ASSERT_TRUE(onMain);
    }
}

// #359: Lua's options carry the rim's own colours (TransitionOptions.rampColors), over the project's
// ramp; a bad list is an error naming the field
TEST(ScreenTransitionController, LuaOptionsTakeRampColors){
    lua_State* L = LuaBinding::getLuaState();
    ASSERT_NE(L, nullptr);
    const auto run = [L](const char* code){
        if (luaL_loadstring(L, code) != LUA_OK || lua_pcall(L, 0, 0, 0) != LUA_OK){
            std::string error = lua_tostring(L, -1) ? lua_tostring(L, -1) : "(error)";
            lua_pop(L, 1);
            return error;
        }
        return std::string();
    };

    ScreenTransition::reset();
    ASSERT_EQ(run("Transition.cover('fade', 0.5, {color = '#000000', rampColors = {'#102030', Vector4(1, 0.5, 0, 1)}})"), "");
    const std::vector<Rgba8> expected = {Rgba8{0x10, 0x20, 0x30, 255}, Rgba8{255, 128, 0, 255}};
    EXPECT_EQ(ScreenTransition::getRampColors(), expected);

    std::string error = run("Transition.cover('fade', 0.5, {ramp_colors = {'#102030', 'blue'}})");
    EXPECT_NE(error.find("rampColors[2] must be"), std::string::npos) << error;
    error = run("Transition.cover('fade', 0.5, {rampColors = {}})");
    EXPECT_NE(error.find("rampColors must list 1..16"), std::string::npos) << error;
    error = run("Transition.cover('fade', 0.5, {rampColors = '#102030'})");
    EXPECT_NE(error.find("rampColors must be a list"), std::string::npos) << error;
    ScreenTransition::reset();
}

TEST(ScreenTransitionNames, RoundTrip){
    for (TransitionKind kind : kAllKinds){
        TransitionKind parsed;
        ASSERT_TRUE(transitionKindFromName(transitionKindName(kind), parsed));
        EXPECT_EQ(parsed, kind);
    }
    TransitionKind kind;
    EXPECT_FALSE(transitionKindFromName("swirl", kind));
    EXPECT_EQ(applyTransitionEase(TransitionEase::CUBIC_IN_OUT, 0.5f), 0.5f);
    EXPECT_EQ(applyTransitionEase(TransitionEase::CUBIC_IN, 1.0f), 1.0f);
}

// R13's GameObject centre: the iris stays on the point it last saw once the GameObject's scene
// is no longer running (Transition.loadScene's factory deletes that scene), instead of following
// (or reading) the old scene
TEST(ScreenTransitionController, IrisCentreIsLatchedOnceItsSceneStops){
    Scene* scene = new Scene();
    const Entity camera = scene->createEntity();
    scene->addComponent<Transform>(camera, Transform());
    scene->addComponent<CameraComponent>(camera, CameraComponent());
    scene->setCamera(camera);
    const Entity target = scene->createEntity();
    scene->addComponent<Transform>(target, Transform());
    Engine::setScene(scene);
    // after setScene: where a view exists (a GPU suite ran before) it loads the scene, whose
    // first update of the transforms and camera would replace these
    scene->getComponent<Transform>(target).worldPosition = Vector3(0.5f, 0.0f, 0.0f);
    scene->getComponent<CameraComponent>(camera).viewProjectionMatrix = Matrix4();

    TransitionOptions options;
    options.centerScene = scene;
    options.centerObject = target;
    TransitionGrid grid;
    grid.artWidth = grid.artHeight = grid.targetWidth = grid.targetHeight = 100.0f;
    auto centreX = [&](){
        return ScreenTransition::makeUniforms(TransitionKind::IRIS, options, 0.5f, TransitionPhase::COVER, grid).params0.x;
    };
    EXPECT_NEAR(centreX(), 75.0f, 1e-3f) << "on the GameObject while its scene runs";

    // replaced by another scene: the GameObject moving afterwards does not move the iris
    Scene next;
    Engine::setScene(&next);
    ASSERT_FALSE(Engine::isSceneRunning(scene));
    scene->getComponent<Transform>(target).worldPosition = Vector3(-0.5f, 0.0f, 0.0f);
    ASSERT_NEAR(centreX(), 75.0f, 1e-3f) << "latched once its scene stopped";

    // and deleted for real, as the generated factory does: nothing reads it any more
    delete scene;
    EXPECT_NEAR(centreX(), 75.0f, 1e-3f) << "the latched point after the scene is gone";
    Engine::removeScene(&next);
}

// A loadScene whose cover is held long past its length (a slow GPU creating the new scene's shaders
// held one for two minutes, which looked like a black screen) logs once what it waits for after 5 s,
// then every 30 s; a load that completes on time logs nothing
namespace {
    size_t heldCoverLines(const test::LogCapture& log, std::string* last = nullptr){
        const std::vector<test::TestSystem::LogEntry> lines = log.entries(0, "[transition] cover held");
        if (last && !lines.empty())
            *last = lines.back().message;
        return lines.size();
    }

    // a frame as the engine runs it: the deferred load (unless held back), the transition, the
    // load's bookkeeping
    void heldCoverFrame(double dt, bool applyLoad = true){
        if (applyLoad)
            SceneManager::applyPendingLoad();
        ScreenTransition::update(dt);
        SceneManager::updateLoading();
    }
}

TEST(ScreenTransitionController, ACoverHeldPastItsLengthSaysWhatItWaitsFor){
    ScreenTransition::reset();
    SceneManager::clearAll();
    SceneManager::setLoadingTimeout(600.0f);
    Scene current;
    Scene held;
    Scene quick;
    // before the scenes go, whatever an assertion skipped
    struct Cleanup {
        ~Cleanup(){
            ScreenTransition::stop();
            Engine::removeAllScenes();
            SceneManager::clearAll();
        }
    } cleanup;
    SceneManager::registerScene(57501, "HeldScene", [&held](){ Engine::setScene(&held); });
    SceneManager::registerScene(57502, "QuickScene", [&quick](){ Engine::setScene(&quick); });
    // a scene runs: a load is deferred to the next frame's applyPendingLoad, which the first
    // case never runs, so its load waits for as long as the test likes
    Engine::setScene(&current);

    {
        test::LogCapture log;
        const TransitionHandle handle = ScreenTransition::loadScene("HeldScene", TransitionKind::FADE, 0.8f);
        heldCoverFrame(0.4, false);
        ASSERT_EQ(ScreenTransition::getPhase(), TransitionPhase::HOLD);
        for (int i = 0; i < 9; i++)
            heldCoverFrame(0.5, false);
        EXPECT_EQ(heldCoverLines(log), 0u) << "4.5 s held";
        heldCoverFrame(0.5, false);
        std::string line;
        EXPECT_EQ(heldCoverLines(log, &line), 1u) << "5 s held";
        EXPECT_EQ(line.rfind("[transition] cover held 5.0 s past its 0.36 s: waiting for scene 'HeldScene' to load (0 %)", 0), 0u) << line;
        for (int i = 0; i < 59; i++)
            heldCoverFrame(0.5, false);
        EXPECT_EQ(heldCoverLines(log), 1u) << "34.5 s held";
        heldCoverFrame(0.5, false);
        EXPECT_EQ(heldCoverLines(log, &line), 2u) << "35 s held";
        EXPECT_EQ(line.rfind("[transition] cover held 35.0 s past", 0), 0u) << line;
        EXPECT_FALSE(handle.isDone());
        ScreenTransition::stop();
    }

    {
        test::LogCapture log;
        const TransitionHandle handle = ScreenTransition::loadScene("QuickScene", TransitionKind::FADE, 0.8f);
        for (int i = 0; i < 40 && !handle.isDone(); i++)
            heldCoverFrame(0.1);
        EXPECT_TRUE(handle.isDone()) << "an empty scene loads at once";
        EXPECT_EQ(heldCoverLines(log), 0u);
    }
}

// Vulkan draws a transition through the composite target (Engine::beginCompositeFramebuffer):
// where one can play, every object has its offscreen pipelines from load, so the frame switching
// to the composite finds them ready and no object reloads when a transition starts or ends
TEST(ScreenTransitionController, ACompositeTransitionBakesOffscreenPipelines){
    Scene scene;
    const Entity camera = scene.createEntity();
    scene.addComponent<Transform>(camera, Transform());
    scene.addComponent<CameraComponent>(camera, CameraComponent());
    scene.setCamera(camera);
    auto render = scene.getSystem<RenderSystem>();
    ASSERT_NE(render, nullptr);
    // a GPU suite before this one leaves the Engine drawing into its target, which asks for them
    Framebuffer* target = Engine::getFramebuffer();
    Engine::setFramebuffer(nullptr);
    Engine::setScene(&scene);
    EXPECT_EQ(render->getScenePipelines() & PIP_RTT, 0) << "drawn on the swapchain, offscreen pipelines cost nothing yet";
    Engine::setCompositeExpected(true);
    EXPECT_NE(render->getScenePipelines() & PIP_RTT, 0) << "a game that can play one bakes them from load";
    Engine::setCompositeExpected(false);
    Engine::removeScene(&scene);
    Engine::setFramebuffer(target);
}

}  // namespace jasperengine::pixelart::ScreenTransitionTest_cpp
