// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

// Debug Draw (engine/core/debug/DebugDraw.h, docs/specs/script-debugging.md AC1-AC3): nothing
// while inactive, the three lifetimes, the capped ring and its release, the two Line Renderers the
// shapes fill, the Gizmos toggle, the stroke font, the Lua Debug.draw* arguments and source, no
// allocation while inactive, and the fill's budget.

#include "Engine.h"
#include "Scene.h"
#include "component/LineRendererComponent.h"
#include "component/Transform.h"
#include "debug/DebugDraw.h"
#include "script/LuaBinding.h"
#include "support/AllocationCounter.h"

#include "lua.hpp"
#include "LuaBridge.h"

#include <gtest/gtest.h>

#include <chrono>
#include <cstdio>
#include <string>
#include <vector>

namespace DebugDrawTest_cpp {

using namespace jasperengine;

namespace {

    class DebugDrawTest : public ::testing::Test {
    protected:
        Scene scene;

        void SetUp() override {
            DebugDraw::setActive(true);
            DebugDraw::setVisible(true);
        }

        void TearDown() override {
            DebugDraw::clear();
            DebugDraw::setActive(false);
            DebugDraw::setVisible(true);
        }

        std::vector<DebugShape> shapes() {
            std::vector<DebugShape> out;
            DebugDraw::forEachShape(&scene, [&](const DebugShape& shape) { out.push_back(shape); });
            return out;
        }

        // the line renderer named `name` of the scene's system entities (null when none)
        const LineRendererComponent* lines(const char* name) {
            auto array = scene.getComponentArray<LineRendererComponent>();
            for (size_t i = 0; i < array->size(); i++) {
                if (scene.getEntityName(array->getEntity(i)) == name) return &array->getComponentFromIndex(i);
            }
            return nullptr;
        }

        std::string lua(const std::string& code) {
            lua_State* L = LuaBinding::getLuaState();
            if (luaL_loadbuffer(L, code.data(), code.size(), "@scripts/DrawProbe.lua") != LUA_OK || lua_pcall(L, 0, 0, 0) != LUA_OK) {
                std::string message = lua_tostring(L, -1) ? lua_tostring(L, -1) : "?";
                lua_pop(L, 1);
                return message;
            }
            return "";
        }
    };

}

TEST_F(DebugDrawTest, InactiveCallsRecordNothing) {
    DebugDraw::setActive(false);
    DebugDraw::line(&scene, Vector3(0, 0, 0), Vector3(1, 0, 0));
    DebugDraw::wireSphere(&scene, Vector3(0, 0, 0), 1.0f);
    DebugDraw::text(&scene, Vector3(0, 0, 0), "hi");
    EXPECT_EQ(scene.findDebugDraw(), nullptr);
    EXPECT_EQ(DebugDraw::shapeCount(&scene), 0u);
}

TEST_F(DebugDrawTest, AStepShapeLivesUntilTheNextFixedStepStarts) {
    DebugDraw::beginFixedStep();
    DebugDraw::line(&scene, Vector3(0, 0, 0), Vector3(1, 0, 0));
    DebugDraw::endFixedStep();
    ASSERT_EQ(shapes().front().lifetime, DebugShapeLifetime::Step);
    DebugDraw::prepare(&scene);
    // frames without a step (a high frame rate, or paused): the shape stays
    DebugDraw::beginFrame();
    DebugDraw::prepare(&scene);
    DebugDraw::beginFrame();
    DebugDraw::prepare(&scene);
    EXPECT_EQ(DebugDraw::shapeCount(&scene), 1u);
    DebugDraw::beginFixedStep();
    DebugDraw::prepare(&scene);
    DebugDraw::endFixedStep();
    EXPECT_EQ(DebugDraw::shapeCount(&scene), 0u);
}

// review finding 2: a duration-0 shape drawn in an update lasts that frame: with three frames to
// a fixed step, or at a time scale of 0 (no step starts), the same call never piles up copies
TEST_F(DebugDrawTest, AFrameShapeIsReplacedByTheNextFramesUpdate) {
    for (int frame = 0; frame < 300; frame++) {
        DebugDraw::beginFrame();
        if (frame % 3 == 0 && frame < 30) {
            DebugDraw::beginFixedStep();
            DebugDraw::endFixedStep();
        }
        DebugDraw::line(&scene, Vector3(static_cast<float>(frame), 0, 0), Vector3(0, 0, 0));
        DebugDraw::prepare(&scene);
        ASSERT_EQ(DebugDraw::shapeCount(&scene), 1u) << "frame " << frame;
        ASSERT_FLOAT_EQ(shapes().front().a.x, static_cast<float>(frame));
    }
    EXPECT_EQ(DebugDraw::overflow(&scene), 0u);
    ASSERT_EQ(shapes().front().lifetime, DebugShapeLifetime::Frame);
    // paused (no update runs): it stays
    DebugDraw::prepare(&scene);
    DebugDraw::prepare(&scene);
    EXPECT_EQ(DebugDraw::shapeCount(&scene), 1u);
    DebugDraw::beginFrame();
    DebugDraw::prepare(&scene);
    EXPECT_EQ(DebugDraw::shapeCount(&scene), 0u);
}

TEST_F(DebugDrawTest, ATimedShapeLivesItsUnscaledSeconds) {
    DebugDrawStyle style;
    style.duration = 0.5f;
    const double start = Engine::getUnscaledTime();
    DebugDraw::line(&scene, Vector3(0, 0, 0), Vector3(1, 0, 0), style);
    ASSERT_EQ(shapes().size(), 1u);
    EXPECT_DOUBLE_EQ(shapes()[0].expires, start + 0.5);
    DebugDraw::beginFixedStep();
    DebugDraw::endFixedStep();
    DebugDrawState& state = scene.getDebugDraw();
    state.prune(DebugDraw::fixedSteps(), DebugDraw::frames(), start + 0.4);
    EXPECT_EQ(state.size(), 1u);
    state.prune(DebugDraw::fixedSteps(), DebugDraw::frames(), start + 0.6);
    EXPECT_EQ(state.size(), 0u);
}

TEST_F(DebugDrawTest, ASceneShapeLivesUntilClear) {
    DebugDrawStyle style;
    style.duration = -1.0f;
    DebugDraw::wireBox(&scene, Vector3(0, 0, 0), Vector3(1, 1, 1), Quaternion::IDENTITY, style);
    for (int i = 0; i < 5; i++) {
        DebugDraw::beginFrame();
        DebugDraw::beginFixedStep();
        DebugDraw::endFixedStep();
    }
    scene.getDebugDraw().prune(DebugDraw::fixedSteps(), DebugDraw::frames(), Engine::getUnscaledTime() + 1000.0);
    EXPECT_EQ(DebugDraw::shapeCount(&scene), 1u);
    DebugDraw::clear();
    EXPECT_EQ(DebugDraw::shapeCount(&scene), 0u);
}

TEST_F(DebugDrawTest, AFullRingReplacesItsOldestAndCountsIt) {
    for (size_t i = 0; i < DebugDraw::CAPACITY + 5; i++) {
        DebugDraw::line(&scene, Vector3(static_cast<float>(i), 0, 0), Vector3(0, 0, 0));
    }
    EXPECT_EQ(DebugDraw::shapeCount(&scene), DebugDraw::CAPACITY);
    EXPECT_EQ(DebugDraw::overflow(&scene), 5u);
    EXPECT_FLOAT_EQ(shapes().front().a.x, 5.0f);
    EXPECT_FLOAT_EQ(shapes().back().a.x, static_cast<float>(DebugDraw::CAPACITY + 4));
}

TEST_F(DebugDrawTest, AnIdleRingIsFreed) {
    DebugDraw::line(&scene, Vector3(0, 0, 0), Vector3(1, 0, 0));
    DebugDrawState& state = scene.getDebugDraw();
    EXPECT_TRUE(state.allocated());
    DebugDraw::beginFrame();
    state.prune(DebugDraw::fixedSteps(), DebugDraw::frames(), 0.0);
    state.releaseIfIdle(100.0);
    EXPECT_TRUE(state.allocated());
    state.releaseIfIdle(100.0 + DebugDraw::RELEASE_AFTER + 0.1);
    EXPECT_FALSE(state.allocated());
}

TEST_F(DebugDrawTest, ShapesFillTheDepthTestedAndOnTopLines) {
    DebugDrawStyle onTop;
    onTop.depthTest = false;
    DebugDraw::line(&scene, Vector3(0, 0, 0), Vector3(1, 0, 0));
    DebugDraw::wireBox(&scene, Vector3(0, 0, 0), Vector3(1, 2, 3), Quaternion::IDENTITY);
    DebugDraw::wireSphere(&scene, Vector3(0, 0, 0), 1.0f, onTop);
    DebugDraw::prepare(&scene);
    const LineRendererComponent* tested = lines("Debug Draw");
    const LineRendererComponent* top = lines("Debug Draw (On Top)");
    ASSERT_NE(tested, nullptr);
    ASSERT_NE(top, nullptr);
    EXPECT_EQ(tested->lines.size(), 1u + 12u);
    EXPECT_EQ(top->lines.size(), 72u);
    EXPECT_EQ(top->depthTest, MaterialDepthTest::ALWAYS);
    EXPECT_EQ(tested->depthTest, MaterialDepthTest::AUTO);
    // a box of size (1, 2, 3) at the origin: its corners at +-0.5, +-1, +-1.5
    float maxY = 0.0f;
    for (const LineData& line : tested->lines) maxY = std::max(maxY, line.pointA.y);
    EXPECT_FLOAT_EQ(maxY, 1.0f);
}

TEST_F(DebugDrawTest, HiddenShapesAreKeptAndNotDrawn) {
    DebugDraw::line(&scene, Vector3(0, 0, 0), Vector3(1, 0, 0));
    DebugDraw::prepare(&scene);
    ASSERT_NE(lines("Debug Draw"), nullptr);
    EXPECT_EQ(lines("Debug Draw")->lines.size(), 1u);
    DebugDraw::setVisible(false);
    DebugDraw::prepare(&scene);
    EXPECT_EQ(lines("Debug Draw")->lines.size(), 0u);
    EXPECT_EQ(DebugDraw::shapeCount(&scene), 1u);
}

TEST_F(DebugDrawTest, TextIsDrawnWithTheStrokeFont) {
    std::vector<std::pair<Vector3, Vector3>> segments;
    const auto emit = [&](const Vector3& a, const Vector3& b) { segments.emplace_back(a, b); };
    // A: "00 04 26 44 40|03 43": four segments, then one
    DebugDraw::emitText("A", Vector3(0, 0, 0), Vector3(1, 0, 0), Vector3(0, 1, 0), 6.0f, emit);
    ASSERT_EQ(segments.size(), 5u);
    // the baseline centred on the anchor: the glyph's 4 units of ink around x = 0
    EXPECT_FLOAT_EQ(segments[0].first.x, -2.0f);
    EXPECT_FLOAT_EQ(segments[1].second.y, 6.0f);
    segments.clear();
    DebugDraw::emitText(" ", Vector3(0, 0, 0), Vector3(1, 0, 0), Vector3(0, 1, 0), 6.0f, emit);
    EXPECT_TRUE(segments.empty());
    // lowercase is its capital, smaller; a byte outside ASCII is '?'
    DebugDraw::emitText("a", Vector3(0, 0, 0), Vector3(1, 0, 0), Vector3(0, 1, 0), 6.0f, emit);
    EXPECT_EQ(segments.size(), 5u);
    segments.clear();
    DebugDraw::emitText("\xC3", Vector3(0, 0, 0), Vector3(1, 0, 0), Vector3(0, 1, 0), 6.0f, emit);
    EXPECT_FALSE(segments.empty());
}

TEST_F(DebugDrawTest, TextIsCutAtItsMaximum) {
    const std::string longText(200, 'x');
    DebugDraw::text(&scene, Vector3(0, 0, 0), longText);
    ASSERT_EQ(shapes().size(), 1u);
    EXPECT_EQ(std::string(shapes()[0].text).size(), DebugDraw::MAX_TEXT);
}

TEST_F(DebugDrawTest, LuaShapesKeepTheirSourceLineAndScene) {
    lua_State* L = LuaBinding::getLuaState();
    luabridge::setGlobal(L, &scene, "probeScene");
    ASSERT_EQ(lua("local Probe = {scene = probeScene, entity = 7, __name = 'Probe'}\n"
                  "function Probe:run()\n"
                  "  Debug.drawLine(Vector3(0, 0, 0), Vector3(1, 2, 3), Vector4(1, 0, 0, 1), 2.5)\n"
                  "  Debug.drawWireBox(Vector3(0, 0, 0), Vector3(1, 1, 1), Quaternion(), Vector3(0, 1, 0), -1, false)\n"
                  "  Debug.drawText(Vector3(0, 1, 0), 'hp 10')\n"
                  "end\n"
                  "Probe:run()"), "");
    const std::vector<DebugShape> drawn = shapes();
    ASSERT_EQ(drawn.size(), 3u);
    EXPECT_EQ(drawn[0].kind, DebugShapeKind::Line);
    EXPECT_EQ(DebugDraw::sourceName(drawn[0].source), "@scripts/DrawProbe.lua");
    EXPECT_EQ(drawn[0].line, 3);
    EXPECT_EQ(drawn[0].entity, static_cast<Entity>(7));
    EXPECT_EQ(drawn[0].lifetime, DebugShapeLifetime::Timed);
    EXPECT_FLOAT_EQ(drawn[0].color.x, 1.0f);
    EXPECT_FLOAT_EQ(drawn[0].b.z, 3.0f);
    EXPECT_EQ(drawn[1].kind, DebugShapeKind::WireBox);
    EXPECT_EQ(drawn[1].lifetime, DebugShapeLifetime::Scene);
    EXPECT_FALSE(drawn[1].depthTest);
    EXPECT_FLOAT_EQ(drawn[1].color.y, 1.0f);
    EXPECT_FLOAT_EQ(drawn[1].color.w, 1.0f);
    EXPECT_EQ(drawn[2].kind, DebugShapeKind::Text);
    EXPECT_STREQ(drawn[2].text, "hp 10");
    // text draws on top by default
    EXPECT_FALSE(drawn[2].depthTest);
    lua("probeScene = nil");
}

TEST_F(DebugDrawTest, LuaArgumentErrorsNameTheArgument) {
    std::string error = lua("Debug.drawLine(Vector3(0, 0, 0), 5)");
    EXPECT_NE(error.find("Debug.drawLine: argument 2 (to) must be a Vector3"), std::string::npos) << error;
    error = lua("Debug.drawRay(Vector3(0, 0, 0), Vector3(1, 0, 0), 'red')");
    EXPECT_NE(error.find("argument 3 (color) must be a Vector4 or Vector3"), std::string::npos) << error;
    error = lua("Debug.drawWireSphere(Vector3(0, 0, 0), 1, nil, -2)");
    EXPECT_NE(error.find("argument 4 (duration) must be 0"), std::string::npos) << error;
    error = lua("Debug.drawWireSphere(Vector3(0, 0, 0), -1)");
    EXPECT_NE(error.find("argument 2 (radius)"), std::string::npos) << error;
    error = lua("Debug.drawText(Vector3(0, 0, 0), {})");
    EXPECT_NE(error.find("argument 2 (text) must be a string"), std::string::npos) << error;
    // inactive: no argument is read
    DebugDraw::setActive(false);
    EXPECT_EQ(lua("Debug.drawLine(nil, nil)"), "");
    EXPECT_EQ(lua("assert(Debug.drawEnabled == false)"), "");
    DebugDraw::setActive(true);
    EXPECT_EQ(lua("assert(Debug.drawEnabled == true)"), "");
}

TEST_F(DebugDrawTest, InactiveCallsAllocateNothing) {
    DebugDraw::setActive(false);
    lua_State* L = LuaBinding::getLuaState();
    ASSERT_EQ(lua("drawA, drawB = Vector3(0, 0, 0), Vector3(1, 0, 0)\n"
                  "function drawProbe() for i = 1, 1000 do Debug.drawLine(drawA, drawB) Debug.drawWireSphere(drawA, 1) end end\n"
                  "drawProbe()"), "");
    lua_gc(L, LUA_GCCOLLECT, 0);
    lua_gc(L, LUA_GCSTOP, 0);
    // warmed: the stack the calls need exists
    lua_getglobal(L, "drawProbe");
    ASSERT_EQ(lua_pcall(L, 0, 0, 0), LUA_OK);
    const int beforeKb = lua_gc(L, LUA_GCCOUNT, 0);
    const int beforeB = lua_gc(L, LUA_GCCOUNTB, 0);
    testsupport::ThreadAllocationCount allocations;
    lua_getglobal(L, "drawProbe");
    const int status = lua_pcall(L, 0, 0, 0);
    const uint64_t cpp = allocations.count();
    const int afterKb = lua_gc(L, LUA_GCCOUNT, 0);
    const int afterB = lua_gc(L, LUA_GCCOUNTB, 0);
    lua_gc(L, LUA_GCRESTART, 0);
    ASSERT_EQ(status, LUA_OK);
    EXPECT_EQ((afterKb * 1024 + afterB) - (beforeKb * 1024 + beforeB), 0);
    if (testsupport::countsAllocations()) {
        EXPECT_EQ(cpp, 0u);
    }
    DebugDraw::line(&scene, Vector3(0, 0, 0), Vector3(1, 0, 0));
    EXPECT_EQ(scene.findDebugDraw(), nullptr);
    lua("drawA, drawB, drawProbe = nil, nil, nil");
}

// review finding 8: the Lua path too (the caller's chunk name looked up without a copy)
TEST_F(DebugDrawTest, LuaRecordingAllocatesNothingOnceTheRingExists) {
    lua_State* L = LuaBinding::getLuaState();
    // a script method (its self names the scene)
    luabridge::setGlobal(L, &scene, "probeScene");
    ASSERT_EQ(lua("drawA, drawB = Vector3(0, 0, 0), Vector3(1, 0, 0)\n"
                  "drawOwner = {scene = probeScene, entity = 3, __name = 'Probe'}\n"
                  "function drawOwner:run() for i = 1, 200 do Debug.drawLine(drawA, drawB) Debug.drawWireSphere(drawA, 1) end end\n"
                  "function drawProbe() drawOwner:run() end"), "");
    lua_getglobal(L, "drawProbe");
    ASSERT_EQ(lua_pcall(L, 0, 0, 0), LUA_OK);
    testsupport::ThreadAllocationCount allocations;
    lua_getglobal(L, "drawProbe");
    const int status = lua_pcall(L, 0, 0, 0);
    const uint64_t cpp = allocations.count();
    ASSERT_EQ(status, LUA_OK);
    if (testsupport::countsAllocations()) {
        EXPECT_EQ(cpp, 0u);
    }
    EXPECT_GE(DebugDraw::shapeCount(&scene) + DebugDraw::overflow(&scene), 400u);
    lua("drawA, drawB, drawProbe, drawOwner, probeScene = nil, nil, nil, nil, nil");
}

TEST_F(DebugDrawTest, RecordingAllocatesNothingOnceTheRingExists) {
    DebugDraw::line(&scene, Vector3(0, 0, 0), Vector3(1, 0, 0));
    testsupport::ThreadAllocationCount allocations;
    for (int i = 0; i < 1000; i++) {
        DebugDraw::line(&scene, Vector3(0, 0, 0), Vector3(1, 0, 0));
        DebugDraw::wireSphere(&scene, Vector3(0, 0, 0), 1.0f);
        DebugDraw::text(&scene, Vector3(0, 0, 0), "label");
    }
    if (testsupport::countsAllocations()) {
        EXPECT_EQ(allocations.count(), 0u);
    }
}

// R32: 2,048 live shapes into the line buffers
class DebugDrawBench : public DebugDrawTest {};

TEST_F(DebugDrawBench, FillsTheCapacityWithinBudget) {
    DebugDrawStyle timed;
    timed.duration = 100.0f;
    for (size_t i = 0; i < DebugDraw::CAPACITY; i++) {
        const Vector3 at(static_cast<float>(i % 64), 0.0f, static_cast<float>(i / 64));
        if (i % 3 == 0) DebugDraw::wireSphere(&scene, at, 0.5f, timed);
        else if (i % 3 == 1) DebugDraw::wireBox(&scene, at, Vector3(1, 1, 1), Quaternion::IDENTITY, timed);
        else DebugDraw::line(&scene, at, at + Vector3(0, 1, 0), timed);
    }
    DebugDraw::prepare(&scene);
    double best = 1e9;
    for (int round = 0; round < 10; round++) {
        const auto start = std::chrono::steady_clock::now();
        DebugDraw::prepare(&scene);
        best = std::min(best, std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count());
    }
    std::printf("[bench] Debug Draw fill of %zu shapes: %.3f ms\n", DebugDraw::CAPACITY, best);
    if (const double slack = testsupport::perfSlack(); slack > 0.0) {
        EXPECT_LE(best, 2.0 * slack);
    }
}

}  // namespace DebugDrawTest_cpp
