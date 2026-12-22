// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

// Lua breakpoints and logpoints (engine/core/script/LuaBreakpoints.h, docs/specs/script-debugging.md
// AC14, AC17): a hit's snapshot, conditions, hit counts, logpoints, coroutines, lines with code,
// Debug.breakPlay() and the pause request, no hook without a breakpoint, and the line hook's cost.

#include "Scene.h"
#include "debug/EventTrace.h"
#include "debug/PlayBreak.h"
#include "log/LogSink.h"
#include "log/Logger.h"
#include "script/LuaBinding.h"
#include "script/LuaBreakpoints.h"
#include "script/LuaHooks.h"
#include "support/AllocationCounter.h"
#include "LogCapture.h"

#include "lua.hpp"
#include "LuaBridge.h"

#include <gtest/gtest.h>

#include <chrono>
#include <cstdio>
#include <memory>
#include <set>
#include <string>
#include <vector>

namespace LuaBreakpointsTest_cpp {

using namespace jasperengine;
using jasperengine::test::LogCapture;

namespace {

    const char* const SCRIPT =
        "local count = 0\n"                         // 1
        "local Mover = {__name = 'Mover'}\n"         // 2
        "function Mover:step(dt)\n"                  // 3
        "    local speed = 2 * dt\n"                 // 4
        "    count = count + 1\n"                    // 5
        "    self.x = (self.x or 0) + speed\n"       // 6
        "    return self.x\n"                        // 7
        "end\n"                                      // 8
        "\n"                                         // 9
        "mover = setmetatable({x = 1, name = 'm'}, {__index = Mover})\n"  // 10
        "function moverLoop() while true do mover:step(0.5) coroutine.yield() end end\n";  // 11

    // the `lua` records with their source, as the Console gets them (R38: a hit's line opens the file)
    struct SourcedRecord {
        std::string text;
        std::string file;
        uint32_t line = 0;
    };
    class BreakpointSourceSink : public LogSink {
    public:
        std::vector<SourcedRecord>* out;
        explicit BreakpointSourceSink(std::vector<SourcedRecord>* out): out(out) {}
        void write(const LogRecord& record) override {
            if (record.category == &logCategoryLua()) out->push_back({std::string(record.text), std::string(record.file), record.line});
        }
        Delivery delivery() const override { return Delivery::Inline; }
        const char* name() const override { return "test-breakpoint-source"; }
    };

    LuaBreakpoint at(uint32_t id, int line) {
        LuaBreakpoint breakpoint;
        breakpoint.id = id;
        breakpoint.file = "scripts/Mover.lua";
        breakpoint.sources = {"@scripts/Mover.lua"};
        breakpoint.line = line;
        return breakpoint;
    }

    class LuaBreakpointsTest : public ::testing::Test {
    protected:
        lua_State* L = nullptr;

        void SetUp() override {
            L = LuaBinding::getLuaState();
            ASSERT_NE(L, nullptr);
            LuaBreakpoints::set({});
            LuaBreakpoints::clearHits();
            LuaBreakpoints::setActive(true);
            PlayBreak::setEnabled(true);
            PlayBreak::take();
            ASSERT_EQ(load(SCRIPT), "");
        }

        void TearDown() override {
            LuaBreakpoints::set({});
            LuaBreakpoints::clearHits();
            LuaBreakpoints::setActive(false);
            PlayBreak::setEnabled(false);
            run("mover, moverLoop, moverCo = nil, nil, nil; collectgarbage()");
        }

        std::string load(const std::string& code) {
            if (luaL_loadbuffer(L, code.data(), code.size(), "@scripts/Mover.lua") != LUA_OK || lua_pcall(L, 0, 0, 0) != LUA_OK) {
                std::string message = lua_tostring(L, -1) ? lua_tostring(L, -1) : "?";
                lua_pop(L, 1);
                return message;
            }
            return "";
        }

        std::string run(const std::string& code) {
            if (luaL_loadbuffer(L, code.data(), code.size(), "=test") != LUA_OK || lua_pcall(L, 0, 0, 0) != LUA_OK) {
                std::string message = lua_tostring(L, -1) ? lua_tostring(L, -1) : "?";
                lua_pop(L, 1);
                return message;
            }
            return "";
        }

        static std::string valueOf(const std::vector<std::pair<std::string, std::string>>& values, const std::string& name) {
            for (const auto& [key, value] : values) {
                if (key == name) return value;
            }
            return "<none>";
        }
    };

}

TEST_F(LuaBreakpointsTest, NoBreakpointNoHook) {
    EXPECT_FALSE(LuaHooks::armed(LuaHooks::Client::Breakpoints));
    EXPECT_EQ(lua_gethook(L), nullptr);
    LuaBreakpoints::set({at(1, 5)});
    EXPECT_TRUE(LuaHooks::armed(LuaHooks::Client::Breakpoints));
    LuaBreakpoint disabled = at(1, 5);
    disabled.enabled = false;
    LuaBreakpoints::set({disabled});
    EXPECT_FALSE(LuaHooks::armed(LuaHooks::Client::Breakpoints));
    EXPECT_EQ(lua_gethook(L), nullptr);
}

// review finding 7: outside the editor's Play (Edit mode) breakpoints arm nothing and never hit
TEST_F(LuaBreakpointsTest, NotActiveNoHookAndNoHit) {
    LuaBreakpoints::setActive(false);
    LuaBreakpoints::set({at(1, 6)});
    EXPECT_FALSE(LuaHooks::armed(LuaHooks::Client::Breakpoints));
    EXPECT_EQ(lua_gethook(L), nullptr);
    ASSERT_EQ(run("mover:step(0.5)"), "");
    EXPECT_EQ(LuaBreakpoints::hitTotal(), 0u);
    LuaBreakpoints::setActive(true);
    EXPECT_TRUE(LuaHooks::armed(LuaHooks::Client::Breakpoints));
    ASSERT_EQ(run("mover:step(0.5)"), "");
    EXPECT_EQ(LuaBreakpoints::hitTotal(), 1u);
}

// review finding 4: a condition runs under an instruction budget; one that loops or fails turns its
// breakpoint off with the reason, and the game goes on
TEST_F(LuaBreakpointsTest, AConditionThatLoopsOrFailsTurnsTheBreakpointOff) {
    LogCapture log;
    LuaBreakpoint looping = at(1, 5);
    looping.condition = "(function() while true do end end)()";
    LuaBreakpoint failing = at(2, 6);
    failing.condition = "nil + dt";
    LuaBreakpoints::set({looping, failing});
    ASSERT_EQ(run("mover:step(0.5)"), "");
    EXPECT_EQ(LuaBreakpoints::hitTotal(), 0u);
    EXPECT_NE(LuaBreakpoints::disabledReason(1).find("ran past 1000000 instructions"), std::string::npos)
        << LuaBreakpoints::disabledReason(1);
    EXPECT_NE(LuaBreakpoints::disabledReason(2).find("its condition failed"), std::string::npos) << LuaBreakpoints::disabledReason(2);
    ASSERT_EQ(LuaBreakpoints::list().size(), 2u);
    EXPECT_FALSE(LuaBreakpoints::list()[0].enabled);
    EXPECT_FALSE(LuaBreakpoints::list()[1].enabled);
    EXPECT_FALSE(LuaHooks::armed(LuaHooks::Client::Breakpoints)) << "none left enabled";
    EXPECT_EQ(log.count(D_LOG_WARN, "turned off"), 2u);
    // handed back unchanged by the editor, they stay off
    LuaBreakpoints::set({looping, failing});
    EXPECT_FALSE(LuaBreakpoints::disabledReason(1).empty());
    // the state is usable, conditions still work after a reset
    LuaBreakpoint fine = at(3, 6);
    fine.condition = "self.x > 0";
    LuaBreakpoints::set({fine});
    ASSERT_EQ(run("mover:step(0.5)"), "");
    EXPECT_EQ(LuaBreakpoints::hitTotal(), 1u);
}

TEST_F(LuaBreakpointsTest, AHitRecordsItsSnapshotAndAsksForThePause) {
    LogCapture log;
    std::vector<SourcedRecord> sourced;
    const Logger::SinkId sink = Logger::addSink(std::make_unique<BreakpointSourceSink>(&sourced));
    LuaBreakpoints::set({at(1, 6)});
    ASSERT_EQ(run("mover:step(0.5)"), "");
    Logger::removeSink(sink);
    bool attached = false;
    for (const SourcedRecord& record : sourced) {
        attached = attached || (record.text.rfind("Breakpoint hit at", 0) == 0 && record.file == "scripts/Mover.lua" && record.line == 6);
    }
    EXPECT_TRUE(attached) << "the hit's Console line carries scripts/Mover.lua:6 (click-to-source)";
    const std::vector<LuaBreakpointHit> hits = LuaBreakpoints::recentHits(10);
    ASSERT_EQ(hits.size(), 1u);
    const LuaBreakpointHit& hit = hits[0];
    EXPECT_EQ(hit.kind, "break");
    EXPECT_EQ(hit.file, "scripts/Mover.lua");
    EXPECT_EQ(hit.line, 6);
    EXPECT_EQ(hit.function, "step");
    EXPECT_EQ(hit.hit, 1u);
    EXPECT_EQ(valueOf(hit.locals, "dt"), "0.5");
    EXPECT_EQ(valueOf(hit.locals, "speed"), "1");
    EXPECT_EQ(valueOf(hit.upvalues, "count"), "1");
    EXPECT_EQ(valueOf(hit.selfFields, "x"), "1");
    EXPECT_EQ(valueOf(hit.selfFields, "name"), "\"m\"");
    EXPECT_NE(hit.traceback.find("scripts/Mover.lua:6"), std::string::npos) << hit.traceback;
    std::string reason;
    EXPECT_TRUE(PlayBreak::take(&reason));
    EXPECT_EQ(reason, "breakpoint scripts/Mover.lua:6");
    EXPECT_EQ(log.count(D_LOG_WARN, "Breakpoint hit at scripts/Mover.lua:6 in step (hit 1)"), 1u);
    EXPECT_EQ(LuaBreakpoints::hitsOf(1), 1u);
}

// review finding 3: a hit in a script released with its scene (the scene unloaded meanwhile), with
// the events trace on: the snapshot names the instance without reading the scene, and the pending
// pause is taken after the scene is gone
TEST_F(LuaBreakpointsTest, AHitInAScriptWhoseSceneIsGoneNeverReadsIt) {
    EventTrace::setLogging(true);
    {
        auto gone = std::make_unique<Scene>();
        luabridge::setGlobal(L, gone.get(), "goneScene");
        ASSERT_EQ(run("boss = {__name = 'Boss', scene = goneScene, entity = 4, __released = true}\n"
                      "mover.__name, mover.scene, mover.entity, mover.__released = 'Mover', goneScene, 3, true\n"
                      "mover.target = boss\n"
                      "goneScene = nil"), "");
    }
    // the Scene is deleted: nothing below may touch it (ASan reports a read)
    LuaBreakpoints::set({at(1, 6)});
    ASSERT_EQ(run("mover:step(0.5)"), "");
    const std::vector<LuaBreakpointHit> hits = LuaBreakpoints::recentHits(10);
    ASSERT_EQ(hits.size(), 1u);
    EXPECT_EQ(valueOf(hits[0].locals, "self"), "Mover (released #3)");
    EXPECT_EQ(valueOf(hits[0].selfFields, "target"), "Boss (released #4)");
    EXPECT_TRUE(PlayBreak::take());
    EventTrace::setLogging(false);
    run("boss = nil");
}

TEST_F(LuaBreakpointsTest, AFalseConditionSkipsTheHit) {
    LuaBreakpoint breakpoint = at(1, 5);
    breakpoint.condition = "self.x > 2";
    LuaBreakpoints::set({breakpoint});
    ASSERT_EQ(run("mover:step(0.5)"), "");   // x 1: skipped
    EXPECT_EQ(LuaBreakpoints::hitTotal(), 0u);
    ASSERT_EQ(run("mover:step(0.5) mover:step(0.5)"), "");   // x 2 then 3
    EXPECT_EQ(LuaBreakpoints::hitTotal(), 1u);
}

TEST_F(LuaBreakpointsTest, AHitCountActsFromThatHitOn) {
    LuaBreakpoint breakpoint = at(1, 7);
    breakpoint.hitCount = 3;
    LuaBreakpoints::set({breakpoint});
    ASSERT_EQ(run("for i = 1, 2 do mover:step(1) end"), "");
    EXPECT_EQ(LuaBreakpoints::hitTotal(), 0u);
    EXPECT_FALSE(PlayBreak::take());
    ASSERT_EQ(run("mover:step(1)"), "");
    ASSERT_EQ(LuaBreakpoints::hitTotal(), 1u);
    EXPECT_EQ(LuaBreakpoints::recentHits(1)[0].hit, 3u);
    EXPECT_TRUE(PlayBreak::take());
}

TEST_F(LuaBreakpointsTest, ALogpointLogsAndGoesOn) {
    LogCapture log;
    LuaBreakpoint breakpoint = at(1, 7);
    breakpoint.logMessage = "x is {self.x}, dt {dt}, {{literal}}, {nope +}";
    LuaBreakpoints::set({breakpoint});
    ASSERT_EQ(run("mover:step(0.5)"), "");
    EXPECT_FALSE(PlayBreak::take());
    ASSERT_EQ(LuaBreakpoints::hitTotal(), 1u);
    const LuaBreakpointHit hit = LuaBreakpoints::recentHits(1)[0];
    EXPECT_EQ(hit.kind, "log");
    EXPECT_EQ(hit.message.rfind("x is 2, dt 0.5, {literal}, {nope +: ", 0), 0u) << hit.message;
    EXPECT_TRUE(hit.locals.empty());
    EXPECT_TRUE(log.contains("x is 2, dt 0.5"));
}

TEST_F(LuaBreakpointsTest, ABreakpointHitsInACoroutineMadeBeforeIt) {
    ASSERT_EQ(run("moverCo = coroutine.create(moverLoop)\ncoroutine.resume(moverCo)"), "");
    LuaBreakpoints::set({at(1, 4)});
    ASSERT_EQ(run("coroutine.resume(moverCo)"), "");
    ASSERT_EQ(LuaBreakpoints::hitTotal(), 1u);
    EXPECT_EQ(LuaBreakpoints::recentHits(1)[0].line, 4);
}

TEST_F(LuaBreakpointsTest, NearestCodeLineCoversNestedFunctions) {
    std::set<int> lines;
    std::string error;
    ASSERT_TRUE(LuaBreakpoints::codeLines(SCRIPT, "@scripts/Mover.lua", lines, error)) << error;
    // inside the nested function Mover:step
    EXPECT_TRUE(lines.count(4));
    EXPECT_TRUE(lines.count(6));
    EXPECT_FALSE(lines.count(9));
    EXPECT_EQ(LuaBreakpoints::nearestCodeLine(lines, 9), 10);
    EXPECT_EQ(LuaBreakpoints::nearestCodeLine(lines, 4), 4);
    EXPECT_EQ(LuaBreakpoints::nearestCodeLine(lines, 500), *lines.rbegin());
    EXPECT_FALSE(LuaBreakpoints::codeLines("local = 1", "@bad.lua", lines, error));
    EXPECT_NE(error.find("bad.lua:1"), std::string::npos) << error;
}

TEST_F(LuaBreakpointsTest, BreakPlayRecordsAHitAndAsksForThePause) {
    LogCapture log;
    ASSERT_EQ(load("local function stop()\n  local why = 'door'\n  Debug.breakPlay()\nend\nstop()"), "");
    std::string reason;
    ASSERT_TRUE(PlayBreak::take(&reason));
    EXPECT_EQ(reason, "Debug.breakPlay() at scripts/Mover.lua:3");
    ASSERT_EQ(LuaBreakpoints::hitTotal(), 1u);
    const LuaBreakpointHit hit = LuaBreakpoints::recentHits(1)[0];
    EXPECT_EQ(hit.kind, "break_play");
    EXPECT_EQ(valueOf(hit.locals, "why"), "\"door\"");
    EXPECT_TRUE(log.contains("Debug.breakPlay() at scripts/Mover.lua:3"));
    // outside Play: nothing
    PlayBreak::setEnabled(false);
    ASSERT_EQ(load("Debug.breakPlay()"), "");
    EXPECT_FALSE(PlayBreak::take());
    EXPECT_EQ(LuaBreakpoints::hitTotal(), 1u);
}

// R33: a breakpoint in another file costs the line hook's bitset test per line
class LuaBreakpointsBench : public LuaBreakpointsTest {};

TEST_F(LuaBreakpointsBench, AnUnrelatedBreakpointCostsLittle) {
    ASSERT_EQ(run("function benchLoop() local x = 0 for i = 1, 1000000 do x = x + i end return x end"), "");
    auto measure = [&]() {
        double best = 1e9;
        for (int round = 0; round < 3; round++) {
            const auto start = std::chrono::steady_clock::now();
            lua_getglobal(L, "benchLoop");
            EXPECT_EQ(lua_pcall(L, 0, 1, 0), LUA_OK);
            lua_pop(L, 1);
            best = std::min(best, std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count());
        }
        return best;
    };
    const double none = measure();
    LuaBreakpoint other = at(1, 4);
    other.sources = {"@scripts/Other.lua"};
    LuaBreakpoints::set({other});
    const double one = measure();
    std::printf("[bench] 10^6 Lua lines: %.2f ms without a breakpoint, %.2f ms with one elsewhere (x%.2f)\n", none, one, one / none);
    // a ratio of two runs on one machine, not a wall-clock budget: checked on every run (R33)
    EXPECT_LE(one / none, 4.0) << "a breakpoint in another file must cost at most 4x";
    run("benchLoop = nil");
}

}  // namespace LuaBreakpointsTest_cpp
