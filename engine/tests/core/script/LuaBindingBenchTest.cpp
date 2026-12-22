// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// What a call through the Lua bindings costs (docs/specs/S34-player-size.md D6, D8): a value
// type's constructor, operator, method and property (Vector3), an object's method and property
// bound by pointer (a GameObject of a scene), a registry method and a static property. Each case is
// the median of 7 runs of a Lua loop, printed as a [bench] line in nanoseconds per call; the
// benchmark server E compares builds (the shared thunk code, -Os) with them. No budget: the
// numbers are compared between builds of one machine, not against a constant.
//
// OverloadMisses (docs/specs/S92-htmlui-render-cost.md R34, AC20): a call that reaches overload k of
// a set through misses, against overload 1 of the same set, and the dispatch of stock LuaBridge over
// the same overload tables (stockTryOverloadFunctions: its try_overload_functions before S92, kept
// here as the reference). Ratios are printed; the budgets are enforced through perfSlack().
//
// HandleCopy: a GameObject handle's C++ copy (stamped with its scene's unload count at the copy).
//
// EngineEventDispatch (S95 REQ-34): the dispatch of 1 000 scripts' onUpdate.
//
// SceneScriptUpdateCosts (#104): what one scene script's onUpdate costs, over 10 000 scripts of a
// scene (ScriptComponent entries, made and started as a scene's are): an empty handler, then the
// issue's coin script built up call by call, against a bare Lua method call and the dispatch of
// unguarded tables; ns per handler, the median of 7 dispatches.
//
// BulkTransforms (#104, docs/specs/lua-bulk-transforms.md AC3): 10 000 positions set by one
// Scene:setPositions call against a loop of GameObject:setPosition; the ratio is printed, its
// budget enforced through perfSlack().

#include "Scene.h"
#include "script/LuaBinding.h"
#include "Engine.h"
#include "object/GameObject.h"
#include "component/Transform.h"
#include "object/Mesh.h"
#include "math/Quaternion.h"
#include "ecs/EcsTestUtil.h"
#include "component/ScriptComponent.h"
#include "util/FunctionSubscribe.h"
#include "script/ScriptRuntime.h"
#include "support/AllocationCounter.h"

#include "lua.hpp"
#include "LuaBridge.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <iterator>
#include <string>
#include <vector>

namespace LuaBindingBenchTest_cpp {

using namespace jasperengine;
using jasperengine::test::makeTransformEntity;

namespace {

    std::string luaBindingBenchRunLua(lua_State* L, const std::string& code){
        if (luaL_loadstring(L, code.c_str()) != LUA_OK || lua_pcall(L, 0, 0, 0) != LUA_OK){
            std::string error = lua_tostring(L, -1) ? lua_tostring(L, -1) : "(error)";
            lua_pop(L, 1);
            return error;
        }
        return std::string();
    }

    struct BenchCase {
        const char* name;
        const char* body;      // the loop's body (i: the iteration)
        int calls;             // binding calls in one body
    };

    // Stock LuaBridge's try_overload_functions (engine/libs/luabridge3/LuaBridge.h before S92): an
    // error table per call, a pcall and an error string per miss
    template <bool Member>
    int stockTryOverloadFunctions(lua_State* L){
        const int nargs = lua_gettop(L);
        const int effective_args = nargs - (Member ? 1 : 0);

        lua_pushvalue(L, lua_upvalueindex(1));
        const int idx_overloads = nargs + 1;
        const int num_overloads = static_cast<int>(lua_rawlen(L, idx_overloads));

        lua_createtable(L, num_overloads, 0);
        const int idx_errors = nargs + 2;
        int nerrors = 0;

        lua_pushnil(L);
        while (lua_next(L, idx_overloads) != 0){
            lua_rawgeti(L, -1, 1);
            const int overload_arity = static_cast<int>(lua_tointeger(L, -1));
            if (overload_arity >= 0 && overload_arity != effective_args){
                lua_pushfstring(L, "Skipped overload #%d with unmatched arity of %d instead of %d", nerrors, overload_arity, effective_args);
                lua_rawseti(L, idx_errors, ++nerrors);
                lua_pop(L, 2);
                continue;
            }
            lua_pop(L, 1);

            lua_pushnumber(L, 2);
            lua_gettable(L, -2);
            for (int i = 1; i <= nargs; ++i)
                lua_pushvalue(L, i);

            const int err = lua_pcall(L, nargs, LUA_MULTRET, 0);
            if (err == LUA_OK)
                return lua_gettop(L) - nargs - 4;
            if (err != LUA_ERRRUN)
                return lua_error(L);
            lua_rawseti(L, idx_errors, ++nerrors);
            lua_pop(L, 1);
        }

        lua_pushfstring(L, "All %d overloads returned an error:", nerrors);
        for (int i = 1; i <= nerrors; ++i){
            lua_pushfstring(L, "\n%d: ", i);
            lua_rawgeti(L, idx_errors, i);
        }
        lua_concat(L, nerrors * 2 + 1);
        return lua_error(L);
    }

    // Sets the globals <name> (the overload set's dispatcher, on the top of the stack) and
    // stock<name> (stock's dispatch over the same overload table, its upvalue 1)
    void exposeOverloadSet(lua_State* L, const char* name){
        ASSERT_TRUE(lua_iscfunction(L, -1)) << name;
        ASSERT_NE(lua_getupvalue(L, -1, 1), nullptr) << name;
        ASSERT_TRUE(lua_istable(L, -1)) << name;
        lua_pushcclosure(L, &stockTryOverloadFunctions<true>, 1);
        lua_setglobal(L, (std::string("stock") + name).c_str());
        lua_setglobal(L, name);
    }

    // ns per call of the loop body, the median of 7 runs of a loop taking about 20 ms
    double nsPerCall(lua_State* L, const std::string& setup, const std::string& body){
        auto timed = [&](int iterations){
            const std::string code = setup + "\nfor i = 1, " + std::to_string(iterations) + " do\n" + body + "\nend\n";
            const auto start = std::chrono::steady_clock::now();
            const std::string error = luaBindingBenchRunLua(L, code);
            EXPECT_EQ(error, "") << body;
            return std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - start).count() / iterations;
        };
        const double estimate = std::max(timed(50), 1.0);
        const int iterations = std::clamp((int)(20e6 / estimate), 50, 2000000);
        std::vector<double> samples;
        for (int run = 0; run < 7; run++)
            samples.push_back(timed(iterations));
        std::sort(samples.begin(), samples.end());
        return samples[3];
    }

}

TEST(LuaBindingBench, CallsAndProperties){
    lua_State* L = LuaBinding::getLuaState();
    ASSERT_NE(L, nullptr);

    Scene scene;
    const Entity entity = makeTransformEntity(scene);
    const Entity child = makeTransformEntity(scene, entity);
    luabridge::setGlobal(L, &scene, "benchScene");
    lua_pushinteger(L, entity);
    lua_setglobal(L, "benchEntity");
    lua_pushinteger(L, child);
    lua_setglobal(L, "benchChild");

    const BenchCase cases[] = {
        {"Vector3 constructor and operator +", "local w = Vector3(i, 2, 3) + v", 2},
        {"Vector3 method (length)", "s = s + v:length()", 1},
        {"Vector3 property get and set", "v.x = v.y", 2},
        {"Vector3 method with an argument (dotProduct)", "s = s + v:dotProduct(v)", 1},
        {"GameObject method (setPosition)", "go:setPosition(i, 0, 0)", 1},
        {"GameObject method returning a value", "local p = go:getWorldPosition()", 1},
        {"GameObject property get (position)", "local p = go.position", 1},
        {"GameObject returned by value (parent: a handle pushed)", "local p = child.parent", 1},
        {"EntityRegistry method (isEntityCreated)", "local b = benchScene:isEntityCreated(benchEntity)", 1},
        // a Scene pushed with its token (LuaBridge change 12): its own property, and as an argument
        {"Scene property get (sceneTime)", "local t = benchScene.sceneTime", 1},
        {"Scene as an argument (EntityHandle constructor)", "local h = EntityHandle(benchScene, benchEntity)", 1},
        {"static property (Engine.deltatime)", "local d = Engine.deltatime", 1},
    };
    constexpr int iterations = 200000;
    constexpr int runs = 7;

    for (const BenchCase& c : cases){
        const std::string code = std::string("local go = GameObject(benchScene, benchEntity)\n"
                                             "local child = GameObject(benchScene, benchChild)\n"
                                             "local v = Vector3(1, 2, 3)\nlocal s = 0\n"
                                             "for i = 1, ") + std::to_string(iterations) + " do\n" + c.body + "\nend\n";
        ASSERT_EQ(luaBindingBenchRunLua(L, code), "") << c.name;   // warm-up, and the body must run
        std::vector<double> samples;
        for (int run = 0; run < runs; run++){
            const auto start = std::chrono::steady_clock::now();
            luaBindingBenchRunLua(L, code);
            const double ns = std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - start).count();
            samples.push_back(ns / ((double)iterations * c.calls));
        }
        std::sort(samples.begin(), samples.end());
        std::printf("[bench] Lua binding %s: %.1f ns per call\n", c.name, samples[runs / 2]);
    }

    lua_pushnil(L);
    lua_setglobal(L, "benchScene");
    luaBindingBenchRunLua(L, "collectgarbage()");
}

// A handle's C++ copy (a copy is stamped with its scene's unload count of now): ns per copy, the
// median of 7 runs, printed; no budget, compared between builds of one machine
TEST(LuaBindingBench, HandleCopy){
    Scene scene;
    const GameObject source(&scene, makeTransformEntity(scene));
    constexpr int copies = 2000000;
    constexpr int runs = 7;
    std::vector<double> samples;
    uint64_t sum = 0;
    for (int run = 0; run < runs; run++){
        const auto start = std::chrono::steady_clock::now();
        for (int i = 0; i < copies; i++){
            const GameObject copy = source;
            sum += copy.getEntity();
        }
        samples.push_back(std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - start).count() / copies);
    }
    std::sort(samples.begin(), samples.end());
    EXPECT_EQ(sum, (uint64_t)source.getEntity() * copies * runs);
    std::printf("[bench] EntityHandle copy: %.2f ns per copy\n", samples[runs / 2]);
}

// S95 REQ-34: 1 000 scripts' onUpdate (RegisterEngineEvent), one Engine.onUpdate dispatch; the
// handler is looked up by name at each call (REQ-7), within 5% of the dispatch before it (builds
// compared on one machine, as above)
TEST(LuaBindingBench, EngineEventDispatch){
    lua_State* L = LuaBinding::getLuaState();
    ASSERT_NE(L, nullptr);

    constexpr int scripts = 1000;
    ASSERT_EQ(luaBindingBenchRunLua(L, "benchDispatch = {}\n"
                        "local Script = {}\n"
                        "function Script:onUpdate() self.n = self.n + 1 end\n"
                        "for i = 1, " + std::to_string(scripts) + " do\n"
                        "  local instance = setmetatable({ n = 0 }, { __index = Script })\n"
                        "  RegisterEngineEvent(instance, 'onUpdate', 'benchDispatch' .. i)\n"
                        "  benchDispatch[i] = instance\n"
                        "end\n"), "");
    for (int i = 0; i < 20; i++) Engine::onUpdate.call();   // warm-up
    constexpr int dispatches = 200;
    constexpr int runs = 7;
    std::vector<double> samples;
    for (int run = 0; run < runs; run++){
        const auto start = std::chrono::steady_clock::now();
        for (int i = 0; i < dispatches; i++) Engine::onUpdate.call();
        const double ns = std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - start).count();
        samples.push_back(ns / ((double)dispatches * scripts));
    }
    std::sort(samples.begin(), samples.end());
    std::printf("[bench] Lua engine event dispatch (1000 onUpdate): %.1f ns per handler\n", samples[runs / 2]);

    ASSERT_EQ(luaBindingBenchRunLua(L, "assert(benchDispatch[1].n == " + std::to_string(20 + dispatches * runs) + ", 'every dispatch ran')\n"
                        "for i = 1, " + std::to_string(scripts) + " do Engine.onUpdate:remove('benchDispatch' .. i) end\n"
                        "benchDispatch = nil\ncollectgarbage()"), "");
}

TEST(LuaBindingBench, OverloadMisses){
    lua_State* L = LuaBinding::getLuaState();
    ASSERT_NE(L, nullptr);

    Scene scene;
    luabridge::setGlobal(L, &scene, "benchScene");

    // the dispatchers: Mesh:setShaderUniform (4 overloads, float last), Quaternion.__mul under
    // its number-first wrapper (float, Quaternion, Vector3) and the Vector3 constructor (5 overloads,
    // Vector4 last)
    lua_rawgetp(L, LUA_REGISTRYINDEX, luabridge::detail::getClassRegistryKey<Mesh>());
    lua_pushliteral(L, "setShaderUniform");
    lua_rawget(L, -2);
    exposeOverloadSet(L, "setShaderUniform");
    lua_pop(L, 1);
    lua_rawgetp(L, LUA_REGISTRYINDEX, luabridge::detail::getClassRegistryKey<Quaternion>());
    lua_pushliteral(L, "__mul");
    lua_rawget(L, -2);
    ASSERT_NE(lua_getupvalue(L, -1, 1), nullptr);
    exposeOverloadSet(L, "quaternionMul");
    lua_pop(L, 2);
    lua_getglobal(L, "Vector3");
    ASSERT_TRUE(lua_getmetatable(L, -1));
    lua_pushliteral(L, "__call");
    lua_rawget(L, -2);
    exposeOverloadSet(L, "vector3New");
    lua_pop(L, 2);

    struct OverloadForm {
        const char* name;
        const char* first;   // overload 1 of the set
        const char* later;   // overload k, reached through misses
        const char* wrong;   // no overload takes it
    };
    const std::string setup = "local m, q, v2, v3, v4 = Mesh(benchScene), Quaternion(), Vector2(1, 2), Vector3(1, 2, 3), Vector4(1, 2, 3, 4)";
    const OverloadForm forms[] = {
        {"setShaderUniform(name, float)", "%s(m, 'u', v4)", "%s(m, 'u', 0.5)", "pcall(%s, m, 'u', true)"},
        {"Quaternion * Vector3", "%s(q, 2.0)", "%s(q, v3)", "pcall(%s, q, true)"},
        {"Vector3(Vector4)", "%s(Vector3)", "%s(Vector3, v4)", "pcall(%s, Vector3, true)"},
    };
    const char* const dispatchers[] = {"setShaderUniform", "quaternionMul", "vector3New"};

    const double slack = testsupport::perfSlack();
    for (std::size_t i = 0; i < std::size(forms); i++){
        auto body = [&](const char* format, const std::string& dispatcher){
            char text[160];
            std::snprintf(text, sizeof(text), format, dispatcher.c_str());
            return std::string(text);
        };
        const std::string patched = dispatchers[i];
        const std::string stock = std::string("stock") + dispatchers[i];
        const double first = nsPerCall(L, setup, body(forms[i].first, patched));
        const double later = nsPerCall(L, setup, body(forms[i].later, patched));
        const double wrong = nsPerCall(L, setup, body(forms[i].wrong, patched));
        const double stockFirst = nsPerCall(L, setup, body(forms[i].first, stock));
        const double stockLater = nsPerCall(L, setup, body(forms[i].later, stock));
        const double stockWrong = nsPerCall(L, setup, body(forms[i].wrong, stock));
        std::printf("[bench] Lua overload %s: overload 1 %.0f ns (stock %.0f, %.2fx), later %.0f ns (stock %.0f, %.1fx faster), "
                    "later/first %.2f, wrong call %.0f ns (stock %.0f, %.2fx)\n",
                    forms[i].name, first, stockFirst, first / stockFirst, later, stockLater, stockLater / later,
                    later / first, wrong, stockWrong, wrong / stockWrong);
        if (slack > 0.0){
            EXPECT_LE(later, (2.0 * first + 1000.0) * slack) << forms[i].name << ": R34, a later overload";
            EXPECT_LE(first, 1.1 * stockFirst * slack) << forms[i].name << ": R34, overload 1";
            EXPECT_LE(wrong, 1.1 * stockWrong * slack) << forms[i].name << ": R34, a wrong call";
        }
    }

    for (const char* name : dispatchers){
        lua_pushnil(L);
        lua_setglobal(L, name);
        lua_pushnil(L);
        lua_setglobal(L, (std::string("stock") + name).c_str());
    }
    lua_pushnil(L);
    lua_setglobal(L, "benchScene");
    luaBindingBenchRunLua(L, "collectgarbage()");
}

TEST(LuaBindingBench, BulkTransforms){
    lua_State* L = LuaBinding::getLuaState();
    ASSERT_NE(L, nullptr);

    constexpr int objects = 10000;
    Scene scene;
    Entity lastEntity = NULL_ENTITY;
    lua_createtable(L, objects, 0);
    for (int i = 0; i < objects; i++){
        lastEntity = makeTransformEntity(scene);
        lua_pushinteger(L, (lua_Integer)lastEntity);
        lua_rawseti(L, -2, i + 1);
    }
    lua_setglobal(L, "benchIds");
    luabridge::setGlobal(L, &scene, "benchScene");
    // two sets of values, used in turn, so that every call changes every Transform
    ASSERT_EQ(luaBindingBenchRunLua(L, R"(
        benchGos, benchValues = {}, {{}, {}}
        for i, id in ipairs(benchIds) do
            benchGos[i] = GameObject(benchScene, id)
            for k = 1, 2 do
                local v = benchValues[k]
                v[3 * i - 2], v[3 * i - 1], v[3 * i] = i + k, k, -i
            end
        end
        benchTurn = 1
    )"), "");
    const char* const loop = R"(
        local v, gos = benchValues[benchTurn], benchGos
        benchTurn = 3 - benchTurn
        for i = 1, #gos do gos[i]:setPosition(v[3 * i - 2], v[3 * i - 1], v[3 * i]) end
    )";
    const char* const bulk = R"(
        local v = benchValues[benchTurn]
        benchTurn = 3 - benchTurn
        benchScene:setPositions(benchIds, v)
    )";
    auto msPerFrame = [&](const char* code){
        EXPECT_EQ(luaBindingBenchRunLua(L, code), "");   // warm-up
        std::vector<double> samples;
        for (int run = 0; run < 7; run++){
            const auto start = std::chrono::steady_clock::now();
            luaBindingBenchRunLua(L, code);
            samples.push_back(std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count());
        }
        std::sort(samples.begin(), samples.end());
        return samples[3];
    };
    const double perObject = msPerFrame(loop);
    const double inBulk = msPerFrame(bulk);
    std::printf("[bench] Lua 10000 positions: GameObject:setPosition loop %.3f ms, Scene:setPositions %.3f ms (%.1fx)\n",
                perObject, inBulk, perObject / inBulk);
    const double slack = testsupport::perfSlack();
    if (slack > 0.0){
        EXPECT_LE(inBulk * 2.0, perObject * slack) << "AC3: the bulk call at least twice as fast as the loop";
    }
    // the last call wrote the last object
    const Vector3 position = scene.getComponent<Transform>(lastEntity).position;
    EXPECT_TRUE(position == Vector3((float)objects + 1.0f, 1.0f, -(float)objects) || position == Vector3((float)objects + 2.0f, 2.0f, -(float)objects)) << position.x;

    ASSERT_EQ(luaBindingBenchRunLua(L, "benchIds, benchGos, benchValues, benchTurn, benchScene = nil, nil, nil, nil, nil\ncollectgarbage()"), "");
}

namespace {

    constexpr int SCENE_SCRIPTS = 10000;

    // ns per handler of one Engine.onUpdate dispatch over the scene's scripts, the median of 7
    double sceneDispatchNs(int scripts){
        for (int i = 0; i < 5; i++) Engine::onUpdate.call();   // warm-up
        std::vector<double> samples;
        for (int run = 0; run < 7; run++){
            const auto start = std::chrono::steady_clock::now();
            Engine::onUpdate.call();
            samples.push_back(std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - start).count() / scripts);
        }
        std::sort(samples.begin(), samples.end());
        return samples[3];
    }

    // a scene of `scripts` GameObjects, each with the module `code` (a ScriptComponent entry), its
    // instances made, init and onEnable run and started, as a scene's at Play start
    struct BenchScriptScene {
        Scene scene;
        std::vector<Entity> entities;

        BenchScriptScene(lua_State* L, const std::string& path, const std::string& code, int scripts){
            EXPECT_EQ(luaL_loadbuffer(L, code.data(), code.size(), ("@" + path).c_str()), LUA_OK) << lua_tostring(L, -1);
            LuaBinding::setScriptChunk(L, path, -1);
            lua_pop(L, 1);
            for (int i = 0; i < scripts; i++){
                const Entity entity = makeTransformEntity(scene);
                scene.getComponent<Transform>(entity).position = Vector3((float)(i % 100) * 1.5f, 0.0f, (float)(i / 100) * 1.5f);
                ScriptComponent component;
                ScriptEntry entry;
                entry.type = ScriptType::LUA;
                entry.path = path;
                entry.className = "Coin";
                entry.enabled = true;
                component.scripts.push_back(entry);
                scene.addComponent<ScriptComponent>(entity, component);
                entities.push_back(entity);
            }
            LuaBinding::initializeLuaScripts(&scene);
            ScriptRuntime::flushStarts(&scene);
        }

        ~BenchScriptScene(){
            LuaBinding::cleanupLuaScripts(&scene);
        }
    };

}

TEST(LuaBindingBench, SceneScriptUpdateCosts){
    lua_State* L = LuaBinding::getLuaState();
    ASSERT_NE(L, nullptr);

    struct Body { const char* name; const char* code; };
    // the issue's coin (tools/mcp/tests/test_many_moving_objects.py), built up call by call
    const Body bodies[] = {
        {"empty onUpdate", ""},
        {"+ a field write (self.n)", "self.n = self.n + 1"},
        {"+ Time.time", "self.n = self.n + 1\nlocal t = Time.time"},
        {"+ setRotation", "self.n = self.n + 1\nlocal t = Time.time\nself.go:setRotation(0, t * 90, 0)"},
        {"+ Vector3 and position (the coin)", "self.n = self.n + 1\nlocal t = Time.time\nself.go:setRotation(0, t * 90, 0)\n"
                                              "self.go.position = Vector3(self.x, math.sin(t * 2 + self.phase) * 0.5, self.z)"},
    };
    // A fresh scene in each direction. Dispatch looks up onUpdate by name, so replace
    // the method and reset each coin before sampling the next body.
    const std::string sceneCode =
        "local Coin = {}\n"
        "function Coin:init()\n"
        "    self.go = GameObject(self.scene, self.entity)\n"
        "    local p = self.go.position\n"
        "    self.x, self.z, self.n = p.x, p.z, 0\n"
        "    self.phase = (p.x + p.z) * 0.1\n"
        "    RegisterEngineEvent(self, 'onUpdate')\n"
        "end\n"
        "function Coin:resetBenchmark(update)\n"
        "    self.n = 0\n"
        "    self.go:setRotation(0, 0, 0)\n"
        "    self.go.position = Vector3(self.x, 0, self.z)\n"
        "    Coin.onUpdate = update\n"
        "end\n"
        "function Coin:onUpdate() end\nreturn Coin\n";
    const int count = (int)std::size(bodies);
    std::vector<std::vector<double>> results((size_t)count);
    for (int pass = 0; pass < 2; pass++){
        BenchScriptScene bench(L, "bench/coin" + std::to_string(pass) + ".lua", sceneCode, SCENE_SCRIPTS);
        for (int k = 0; k < count; k++){
            const int b = pass == 0 ? k : count - 1 - k;
            const Body& body = bodies[b];
            const std::string reset = std::string("local coin = ...\ncoin:resetBenchmark(function(self)\n") + body.code + "\nend)";
            const luabridge::StackRestore stack(L);
            ASSERT_EQ(luaL_loadstring(L, reset.c_str()), LUA_OK) << lua_tostring(L, -1);
            for (Entity entity : bench.entities){
                const ScriptEntry& entry = bench.scene.getComponent<ScriptComponent>(entity).scripts[0];
                lua_pushvalue(L, -1);
                lua_rawgeti(L, LUA_REGISTRYINDEX, (int)reinterpret_cast<intptr_t>(entry.instance));
                ASSERT_EQ(lua_pcall(L, 1, 0, 0), LUA_OK) << lua_tostring(L, -1);
            }
            lua_pop(L, 1);
            luaBindingBenchRunLua(L, "collectgarbage(); collectgarbage()");
            results[(size_t)b].push_back(sceneDispatchNs(SCENE_SCRIPTS));
            // the handlers ran (the guard let them through)
            if (std::string(body.code).find("self.n") != std::string::npos){
                ScriptEntry& entry = bench.scene.getComponent<ScriptComponent>(bench.entities.back()).scripts[0];
                lua_rawgeti(L, LUA_REGISTRYINDEX, (int)reinterpret_cast<intptr_t>(entry.instance));
                lua_getfield(L, -1, "n");
                EXPECT_GE(lua_tointeger(L, -1), 12) << body.name << ": every dispatch reached the last script";
                lua_pop(L, 2);
            }
            if (pass == 0 && k == 0){
                // the guard's own check, alone
                const std::vector<Entity>& entities = bench.entities;
                std::vector<void*> instances;
                for (Entity entity : entities)
                    instances.push_back(bench.scene.getComponent<ScriptComponent>(entity).scripts[0].instance);
                const auto start = std::chrono::steady_clock::now();
                int active = 0;
                for (int repeat = 0; repeat < 10; repeat++){
                    for (size_t i = 0; i < entities.size(); i++)
                        active += isScriptActive(&bench.scene, entities[i], instances[i]) ? 1 : 0;
                }
                const double activeNs = std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - start).count() / (10.0 * entities.size());
                EXPECT_EQ(active, 10 * (int)entities.size());
                std::printf("[bench] scene script onUpdate, isScriptActive alone: %.1f ns per call\n", activeNs);
            }
        }
    }
    for (int b = 0; b < count; b++)
        std::printf("[bench] scene script onUpdate, %s: %.1f ns per handler (forward), %.1f (backward), %d scripts\n",
                    bodies[b].name, results[(size_t)b][0], results[(size_t)b][1], SCENE_SCRIPTS);

    // LuaBridge's class identity check (engine/libs/luabridge3/PATCHES.md change 10) on, off, on
    // again over the coin
    {
        luaBindingBenchRunLua(L, "collectgarbage(); collectgarbage()");
        const std::string code = std::string("local Coin = {}\n"
            "function Coin:init()\n"
            "    self.go = GameObject(self.scene, self.entity)\n"
            "    local p = self.go.position\n"
            "    self.x, self.z, self.n = p.x, p.z, 0\n"
            "    self.phase = (p.x + p.z) * 0.1\n"
            "    RegisterEngineEvent(self, 'onUpdate')\n"
            "end\n"
            "function Coin:onUpdate()\n") + bodies[count - 1].code + "\nend\nreturn Coin\n";
        BenchScriptScene bench(L, "bench/coin-identity.lua", code, SCENE_SCRIPTS);
        double phases[3];
        for (int phase = 0; phase < 3; phase++){
            luabridge::detail::identityCheckEnabled() = phase != 1;
            phases[phase] = sceneDispatchNs(SCENE_SCRIPTS);
        }
        luabridge::detail::identityCheckEnabled() = true;
        std::printf("[bench] scene script onUpdate, the coin with the class identity check on / off / on again: %.1f / %.1f / %.1f ns per handler\n",
                    phases[0], phases[1], phases[2]);
    }

    // the coin's engine calls alone, in a plain Lua loop (no handler)
    {
        Scene scene;
        const Entity entity = makeTransformEntity(scene);
        luabridge::setGlobal(L, &scene, "benchScene");
        lua_pushinteger(L, entity);
        lua_setglobal(L, "benchEntity");
        const std::string setup = "local go = GameObject(benchScene, benchEntity)\nlocal self = { n = 0, x = 1, z = 2, phase = 0.5 }";
        const BenchCase calls[] = {
            {"self.n = self.n + 1 (a plain table)", "self.n = self.n + 1", 1},
            {"Time.time", "local t = Time.time", 1},
            {"Engine.deltatime", "local t = Engine.deltatime", 1},
            {"math.sin", "local s = math.sin(i)", 1},
            {"go:setRotation(0, y, 0)", "go:setRotation(0, i, 0)", 1},
            {"Vector3(x, y, z)", "local v = Vector3(self.x, i, self.z)", 1},
            {"go.position = Vector3(...)", "go.position = Vector3(self.x, i, self.z)", 1},
        };
        for (const BenchCase& c : calls)
            std::printf("[bench] scene script onUpdate, alone in a loop: %s: %.1f ns\n", c.name, nsPerCall(L, setup, c.body));
        lua_pushnil(L);
        lua_setglobal(L, "benchScene");
    }

    // the references: a bare Lua method call of the same empty handler on 10 000 instances, and the
    // dispatch of unguarded tables (not scene scripts)
    ASSERT_EQ(luaBindingBenchRunLua(L, "local C = {}\nfunction C:onUpdate() end\nbenchBare = {}\n"
                        "for i = 1, " + std::to_string(SCENE_SCRIPTS) + " do benchBare[i] = setmetatable({}, { __index = C }) end"), "");
    const double bare = nsPerCall(L, "local bare = benchBare\nlocal n = #bare", "local o = bare[(i - 1) % n + 1]\no:onUpdate()");
    std::printf("[bench] scene script onUpdate, reference: a bare Lua method call: %.1f ns per call\n", bare);
    ASSERT_EQ(luaBindingBenchRunLua(L, "benchPlain = {}\nlocal C = {}\nfunction C:onUpdate() end\n"
                        "for i = 1, " + std::to_string(SCENE_SCRIPTS) + " do\n"
                        "  local instance = setmetatable({}, { __index = C })\n"
                        "  RegisterEngineEvent(instance, 'onUpdate', 'benchPlain' .. i)\n"
                        "  benchPlain[i] = instance\n"
                        "end"), "");
    const double plain = sceneDispatchNs(SCENE_SCRIPTS);
    std::printf("[bench] scene script onUpdate, reference: unguarded tables' dispatch: %.1f ns per handler\n", plain);
    ASSERT_EQ(luaBindingBenchRunLua(L, "for i = 1, " + std::to_string(SCENE_SCRIPTS) + " do Engine.onUpdate:remove('benchPlain' .. i) end\n"
                        "benchPlain = nil; benchBare = nil; collectgarbage()"), "");
}

// Opt-in (--gtest_also_run_disabled_tests): the issue's coin dispatched for a minute, nothing else,
// for a sampling profiler (perf record) to see where a handler's time goes
TEST(LuaBindingBench, DISABLED_SceneScriptDispatchForAMinute){
    lua_State* L = LuaBinding::getLuaState();
    ASSERT_NE(L, nullptr);
    const std::string code = "local Coin = {}\n"
        "function Coin:init()\n"
        "    self.go = GameObject(self.scene, self.entity)\n"
        "    local p = self.go.position\n"
        "    self.x, self.z, self.phase = p.x, p.z, (p.x + p.z) * 0.1\n"
        "    RegisterEngineEvent(self, 'onUpdate')\n"
        "end\n"
        "function Coin:onUpdate()\n"
        "    local t = Time.time\n"
        "    self.go:setRotation(0, t * 90, 0)\n"
        "    self.go.position = Vector3(self.x, math.sin(t * 2 + self.phase) * 0.5, self.z)\n"
        "end\nreturn Coin\n";
    BenchScriptScene bench(L, "bench/coin-profile.lua", code, SCENE_SCRIPTS);
    std::printf("[bench] dispatching for a minute\n");
    std::fflush(stdout);
    const auto start = std::chrono::steady_clock::now();
    int dispatches = 0;
    while (std::chrono::steady_clock::now() - start < std::chrono::seconds(60)){
        Engine::onUpdate.call();
        dispatches++;
    }
    std::printf("[bench] %d dispatches, %.1f ns per handler\n", dispatches,
                std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - start).count() / ((double)dispatches * SCENE_SCRIPTS));
}

}  // namespace LuaBindingBenchTest_cpp
