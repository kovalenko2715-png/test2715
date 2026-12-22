// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// Each content bundle's view of the Lua (docs/specs/content-bundles.md R19, R21; LuaContentViews.h):
// require resolves in the view of the copy that defined the calling function, one module
// instance per copy, attached scripts through their scene's bundle, compiled copies following the
// views' generation, messages naming path:line, and the hot reload after a mount. A fake views
// object stands for the bundle runtime: bundles of files, a later bundle newer, and the private
// copies some views keep.

#include "script/LuaBinding.h"
#include "script/LuaContentViews.h"
#include "script/LuaReload.h"
#include "component/ScriptComponent.h"
#include "component/Transform.h"
#include "ecs/EcsTestUtil.h"
#include "manager/SceneManager.h"
#include "Scene.h"
#include "TestSystem.h"
#include "support/TestTempDir.h"

#include "lua.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <cstdint>
#include <functional>
#include <map>
#include <string>
#include <vector>

namespace LuaContentViewsTest_cpp {

using namespace jasperengine;

namespace {

    // bundles 0 (base), 1 (old) and 2 (new): a later one is newer. A view sees the newest copy
    // of a path unless it keeps its own (privateCopies); a copy requires in its holder's view.
    class FakeViews : public LuaContentViews {
    public:
        std::vector<std::map<std::string, std::string>> bundles = std::vector<std::map<std::string, std::string>>(3);
        std::map<int, std::map<std::string, int>> privateCopies;   // view -> path -> the bundle whose copy it keeps
        std::map<uint32_t, int> scenes;
        uint64_t gen = 1;
        int reads = 0;

        bool readLua(int view, const std::string& luaPath, LuaChunkSource& out) override {
            reads++;
            int holder = -1;
            auto own = privateCopies.find(view);
            if (own != privateCopies.end()) {
                auto copy = own->second.find(luaPath);
                if (copy != own->second.end()) holder = copy->second;
            }
            for (int bundle = static_cast<int>(bundles.size()) - 1; holder < 0 && bundle >= 0; bundle--) {
                if (bundles[static_cast<size_t>(bundle)].count(luaPath)) holder = bundle;
            }
            if (holder < 0) return false;
            const std::string& bytes = bundles[static_cast<size_t>(holder)].at(luaPath);
            out.bundle = holder;
            out.identity = luaPath + "#" + std::to_string(std::hash<std::string>{}(bytes));
            out.bytes.assign(bytes.begin(), bytes.end());
            return true;
        }
        int bundleOfScene(uint32_t sceneId) override {
            auto scene = scenes.find(sceneId);
            return scene == scenes.end() ? -1 : scene->second;
        }
        uint64_t generation() override { return gen; }

        void put(int bundle, const std::string& path, const std::string& text) {
            bundles[static_cast<size_t>(bundle)][path] = text;
        }
    };

    // `pattern` with its "%s" replaced by `value`
    std::string fill(std::string pattern, const std::string& value) {
        pattern.replace(pattern.find("%s"), 2, value);
        return pattern;
    }

    int appendChunk(lua_State*, const void* bytes, size_t size, void* data) {
        static_cast<std::string*>(data)->append(static_cast<const char*>(bytes), size);
        return 0;
    }

    // `source` as a protected bundle ships it: bytecode of chunk "@<path>"
    std::string bytecode(const std::string& source, const std::string& path) {
        lua_State* scratch = luaL_newstate();
        std::string out;
        EXPECT_EQ(luaL_loadbufferx(scratch, source.data(), source.size(), lua_reload::chunkName(path).c_str(), "t"), LUA_OK);
        EXPECT_EQ(lua_dump(scratch, appendChunk, &out, 0), 0);
        lua_close(scratch);
        return out;
    }

    // a scene registered under an id (the views name its bundle), its scripts released at the end
    struct TestScene {
        Scene scene;
        uint32_t id;
        explicit TestScene(uint32_t sceneId) : id(sceneId) { SceneManager::setScenePtr(id, &scene); }
        ~TestScene() {
            LuaBinding::cleanupLuaScripts(&scene);
            SceneManager::removeScenePtr(id);
        }
        TestScene(const TestScene&) = delete;
        TestScene& operator=(const TestScene&) = delete;

        Entity add(const std::string& path) {
            const Entity entity = test::makeTransformEntity(scene);
            ScriptComponent component;
            ScriptEntry entry;
            entry.type = ScriptType::LUA;
            entry.path = path;
            entry.className = "Enemy";
            entry.enabled = true;
            component.scripts.push_back(entry);
            scene.addComponent<ScriptComponent>(entity, component);
            return entity;
        }
        ScriptEntry& entry(Entity entity) { return scene.getComponent<ScriptComponent>(entity).scripts[0]; }
    };

    class LuaContentViewsTest : public ::testing::Test {
    protected:
        FakeViews views;
        test::TestTempDir plain{"lua-content-views"};
        lua_State* L = nullptr;

        void SetUp() override {
            const std::string luaDir = plain.path().string();
            test::TestSystem::get().setPathProvider({nullptr, [luaDir]() { return luaDir; }, nullptr});
            // installed before the state exists: the new state answers through the views
            setLuaContentViews(&views);
            LuaBinding::recreateLuaState();
            L = LuaBinding::getLuaState();
            ASSERT_NE(L, nullptr);
        }

        void TearDown() override {
            setLuaContentViews(nullptr);
            test::TestSystem::get().clearPathProvider();
            LuaBinding::recreateLuaState();
        }

        // code outside any bundle's copy (view -1): "" or the error
        std::string lua(const std::string& code) {
            const int top = lua_gettop(L);
            std::string error;
            if (luaL_loadbuffer(L, code.data(), code.size(), "=test") != LUA_OK || lua_pcall(L, 0, 0, 0) != LUA_OK)
                error = lua_tostring(L, -1) ? lua_tostring(L, -1) : "(error)";
            lua_settop(L, top);
            return error;
        }

        std::string text(const std::string& expression) {
            EXPECT_EQ(lua("ViewsResult = tostring(" + expression + ")"), "");
            lua_getglobal(L, "ViewsResult");
            const std::string value = lua_tostring(L, -1) ? lua_tostring(L, -1) : "";
            lua_pop(L, 1);
            return value;
        }

        bool truth(const std::string& expression) { return text("(" + expression + ") and true or false") == "true"; }

        // self:<method>() of a script instance, as text
        std::string call(const ScriptEntry& entry, const char* method) {
            const int top = lua_gettop(L);
            std::string result;
            if (LuaBinding::pushScriptInstance(L, entry)) {
                lua_getfield(L, -1, method);
                lua_pushvalue(L, -2);
                if (lua_pcall(L, 1, 1, 0) == LUA_OK) result = luaL_tolstring(L, -1, nullptr);
                else result = std::string("error: ") + lua_tostring(L, -1);
            }
            lua_settop(L, top);
            return result;
        }

        // the instance of a script entry as global `name`
        void expose(const ScriptEntry& entry, const char* name) {
            ASSERT_TRUE(LuaBinding::pushScriptInstance(L, entry));
            lua_setglobal(L, name);
        }

        std::vector<LuaBinding::LuaCopy> copiesOf(const std::string& path, bool module) {
            std::vector<LuaBinding::LuaCopy> out;
            for (LuaBinding::LuaCopy& copy : LuaBinding::getLuaCopies()) {
                if (copy.path == path && copy.module == module) out.push_back(copy);
            }
            return out;
        }
    };

    const char* const SHARED_OLD = R"(
SharedLoads = (SharedLoads or 0) + 1
local Shared = { count = 0 }
function Shared.oldName() return 'old' end
function Shared.bump() Shared.count = Shared.count + 1; return Shared.count end
return Shared
)";

    const char* const SHARED_NEW = R"(
SharedLoads = (SharedLoads or 0) + 1
local Shared = { count = 0 }
function Shared.newName() return 'new' end
function Shared.bump() Shared.count = Shared.count + 1; return Shared.count end
return Shared
)";

    // a probe: its functions run in the view of the bundle that holds it
    const char* const PROBE = R"(
local Shared = require('shared.Shared')
return {
    shared = Shared,
    again = function() return require('shared.Shared') end,
    loaded = function() return package.loaded['shared.Shared'] end,
}
)";

    // B in three copies: bundle 0's (which view 0 keeps), bundle 1's (which view 1 keeps), bundle 2's
    void putB(FakeViews& views) {
        views.put(0, "shared/B.lua", "return { v = 'zero' }");
        views.put(1, "shared/B.lua", "return { v = 'one' }");
        views.put(2, "shared/B.lua", "return { v = 'two' }");
        views.privateCopies[0]["shared/B.lua"] = 0;
        views.privateCopies[1]["shared/B.lua"] = 1;
    }

}

TEST_F(LuaContentViewsTest, OneCopyForTwoViewsIsOneInstance) {
    const char* counter = "CounterLoads = (CounterLoads or 0) + 1\nreturn { n = 0 }\n";
    views.put(1, "shared/Counter.lua", counter);
    views.put(2, "shared/Counter.lua", counter);
    views.put(1, "probe/a.lua", "CounterA = require('shared.Counter')");
    views.put(2, "probe/b.lua", "CounterB = require('shared.Counter')");
    ASSERT_EQ(lua("require('probe.a'); require('probe.b')"), "");
    EXPECT_TRUE(truth("CounterA ~= nil and CounterA == CounterB"));
    EXPECT_EQ(text("CounterLoads"), "1");
    const auto copies = copiesOf("shared/Counter.lua", true);
    ASSERT_EQ(copies.size(), 1u);
    EXPECT_EQ(copies[0].views, (std::vector<int>{1, 2}));
}

// AC7's shape: the old bundle uses Shared.oldName, the newest Shared lacks it, so the old bundle
// keeps its own copy: two instances, each with its own state, each loaded once
TEST_F(LuaContentViewsTest, TwoCopiesAreTwoInstancesWithTheirOwnState) {
    views.put(1, "shared/Shared.lua", SHARED_OLD);
    views.put(2, "shared/Shared.lua", SHARED_NEW);
    views.privateCopies[1]["shared/Shared.lua"] = 1;
    views.put(1, "probe/old.lua", PROBE);
    views.put(2, "probe/new.lua", PROBE);
    ASSERT_EQ(lua("ProbeOld = require('probe.old'); ProbeNew = require('probe.new')"), "");

    EXPECT_TRUE(truth("ProbeOld.shared ~= ProbeNew.shared"));
    EXPECT_EQ(text("ProbeOld.shared.oldName()"), "old");
    EXPECT_TRUE(truth("ProbeNew.shared.oldName == nil and ProbeNew.shared.newName() == 'new'"));
    ASSERT_EQ(lua("ProbeOld.shared.bump(); ProbeOld.shared.bump()"), "");
    EXPECT_EQ(text("ProbeOld.shared.count"), "2");
    EXPECT_EQ(text("ProbeNew.shared.count"), "0");
    // each view's require and package.loaded give its own instance; each copy loaded once
    EXPECT_TRUE(truth("ProbeOld.again() == ProbeOld.shared and ProbeNew.again() == ProbeNew.shared"));
    EXPECT_TRUE(truth("ProbeOld.loaded() == ProbeOld.shared and ProbeNew.loaded() == ProbeNew.shared"));
    EXPECT_EQ(text("SharedLoads"), "2");
    // code of no bundle sees the newest
    EXPECT_TRUE(truth("package.loaded['shared.Shared'] == ProbeNew.shared and require('shared.Shared') == ProbeNew.shared"));

    const auto copies = copiesOf("shared/Shared.lua", true);
    ASSERT_EQ(copies.size(), 2u);
    std::vector<int> chunkViews{copies[0].chunkView, copies[1].chunkView};
    std::sort(chunkViews.begin(), chunkViews.end());
    EXPECT_EQ(chunkViews, (std::vector<int>{1, 2}));
}

// a package.loaded write from a view's code files the value under that view's copy
TEST_F(LuaContentViewsTest, PackageLoadedWritesGoToTheWritersCopy) {
    views.put(1, "shared/Shared.lua", SHARED_OLD);
    views.put(2, "shared/Shared.lua", SHARED_NEW);
    views.privateCopies[1]["shared/Shared.lua"] = 1;
    views.put(1, "probe/old.lua", R"(
return {
    set = function(value) package.loaded['shared.Shared'] = value end,
    get = function() return require('shared.Shared') end,
}
)");
    views.put(2, "probe/new.lua", "return { get = function() return require('shared.Shared') end }");
    ASSERT_EQ(lua("ProbeOld = require('probe.old'); ProbeNew = require('probe.new')"), "");
    ASSERT_EQ(lua("Replacement = { replaced = true }; ProbeOld.set(Replacement)"), "");
    EXPECT_TRUE(truth("ProbeOld.get() == Replacement"));
    EXPECT_TRUE(truth("ProbeNew.get() ~= Replacement and ProbeNew.get().newName() == 'new'"));
    // nil: the next require of that view loads its copy again
    ASSERT_EQ(lua("ProbeOld.set(nil)"), "");
    EXPECT_EQ(text("ProbeOld.get().oldName()"), "old");
    EXPECT_EQ(text("SharedLoads"), "2");
}

// a copy's own requires resolve in the view its holder decided: the newest copy of A (held by
// bundle 0 only) requires in bundle 0's view, where B is bundle 0's own copy
TEST_F(LuaContentViewsTest, ACopyRequiresInItsOwnView) {
    putB(views);
    views.put(0, "shared/A.lua", "return { b = require('shared.B') }");
    views.put(2, "probe/two.lua", "TwoA = require('shared.A'); TwoB = require('shared.B')");
    ASSERT_EQ(lua("require('probe.two')"), "");
    EXPECT_EQ(text("TwoA.b.v"), "zero");
    EXPECT_EQ(text("TwoB.v"), "two");
}

// a function resolves require in the view of the chunk that defined it, whoever calls it, also
// through pcall, coroutines and closures it made
TEST_F(LuaContentViewsTest, LazyRequireResolvesInTheDefiningModulesView) {
    putB(views);
    views.put(0, "shared/M.lua", R"(
local M = {}
function M.get() return require('shared.B') end
function M.viaPcall() local ok, B = pcall(require, 'shared.B'); assert(ok, B); return B end
function M.viaCoroutine() return coroutine.wrap(function() return require('shared.B') end)() end
function M.closure() return function() return require('shared.B') end end
return M
)");
    views.put(2, "probe/two.lua", R"(
local M = require('shared.M')
return {
    lazy = function() return M.get().v end,
    pcall = function() return M.viaPcall().v end,
    coroutine = function() return M.viaCoroutine().v end,
    closure = function() return M.closure()().v end,
    own = function() return require('shared.B').v end,
    ownPcall = function() local ok, B = pcall(require, 'shared.B'); return B.v end,
    ownCoroutine = function()
        local co = coroutine.create(function() return require('shared.B').v end)
        local ok, v = coroutine.resume(co)
        return v
    end,
}
)");
    ASSERT_EQ(lua("Two = require('probe.two')"), "");
    EXPECT_EQ(text("Two.lazy()"), "zero");
    EXPECT_EQ(text("Two.pcall()"), "zero");
    EXPECT_EQ(text("Two.coroutine()"), "zero");
    EXPECT_EQ(text("Two.closure()"), "zero");
    EXPECT_EQ(text("Two.own()"), "two");
    EXPECT_EQ(text("Two.ownPcall()"), "two");
    EXPECT_EQ(text("Two.ownCoroutine()"), "two");
}

// what no bundle holds is read from lua:// and shared; without views the loader is the plain one
TEST_F(LuaContentViewsTest, ContentNoBundleHoldsIsReadAsBefore) {
    test::TestTempDir::write(plain / "plain/util.lua", "return { from = 'plain', b = require('shared.B') }");
    test::TestTempDir::write(plain / "shared/B.lua", "return { v = 'plain' }");
    views.put(2, "shared/B.lua", "return { v = 'two' }");
    views.put(1, "probe/one.lua", "OneUtil = require('plain.util')");
    ASSERT_EQ(lua("require('probe.one')"), "");
    EXPECT_EQ(text("OneUtil.from"), "plain");
    EXPECT_EQ(text("OneUtil.b.v"), "two") << "content outside the bundles requires in the newest view";
    EXPECT_TRUE(truth("rawget(package.loaded, 'plain.util') == OneUtil")) << "a plain entry, as before";

    setLuaContentViews(nullptr);
    EXPECT_EQ(text("require('shared.B').v"), "plain");
    EXPECT_TRUE(truth("getmetatable(package.loaded) == nil"));

    // installed on a live state
    views.put(2, "shared/C.lua", "return { v = 'c' }");
    setLuaContentViews(&views);
    EXPECT_EQ(text("require('shared.C').v"), "c");
    EXPECT_EQ(text("require('shared.B').v"), "plain") << "a plain entry made before keeps answering for its name";
}

// a scene's scripts load through its bundle's view: two copies of one script alive at once, each
// requiring in its own view
TEST_F(LuaContentViewsTest, AttachedScriptsLoadThroughTheScenesBundle) {
    putB(views);
    const char* enemy = R"(
local Enemy = {}
function Enemy:kind() return '%s' end
function Enemy:b() return require('shared.B').v end
return Enemy
)";
    views.put(1, "scripts/Enemy.lua", fill(enemy, "old"));
    views.put(2, "scripts/Enemy.lua", fill(enemy, "new"));
    views.privateCopies[1]["scripts/Enemy.lua"] = 1;
    views.scenes[9101] = 1;
    views.scenes[9102] = 2;

    TestScene oldScene(9101);
    TestScene newScene(9102);
    const Entity oldEntity = oldScene.add("scripts/Enemy.lua");
    const Entity newEntity = newScene.add("scripts/Enemy.lua");
    const Entity newEntity2 = newScene.add("scripts/Enemy.lua");
    LuaBinding::createLuaScripts(&oldScene.scene);
    LuaBinding::createLuaScripts(&newScene.scene);

    EXPECT_EQ(call(oldScene.entry(oldEntity), "kind"), "old");
    EXPECT_EQ(call(newScene.entry(newEntity), "kind"), "new");
    EXPECT_EQ(call(newScene.entry(newEntity2), "kind"), "new");
    EXPECT_EQ(call(oldScene.entry(oldEntity), "b"), "one");
    EXPECT_EQ(call(newScene.entry(newEntity), "b"), "two");

    const auto copies = copiesOf("scripts/Enemy.lua", false);
    ASSERT_EQ(copies.size(), 2u) << "one compiled chunk per copy";
    for (const LuaBinding::LuaCopy& copy : copies) EXPECT_EQ(copy.views, std::vector<int>{copy.chunkView});
}

// the compiled copies follow the views' generation: kept while some view gets them, dropped
// when none does; live instances keep their code
TEST_F(LuaContentViewsTest, ScriptChunksFollowTheGeneration) {
    views.put(2, "scripts/Enemy.lua", "local E = {}\nfunction E:kind() return 'new' end\nreturn E\n");
    views.scenes[9102] = 2;
    TestScene scene(9102);
    const Entity first = scene.add("scripts/Enemy.lua");
    LuaBinding::createLuaScripts(&scene.scene);
    auto copies = copiesOf("scripts/Enemy.lua", false);
    ASSERT_EQ(copies.size(), 1u);
    const std::string identity = copies[0].identity;

    views.gen++;   // a mount that changed nothing of it
    const Entity second = scene.add("scripts/Enemy.lua");
    const int readsBefore = views.reads;
    LuaBinding::createLuaScripts(&scene.scene);
    EXPECT_EQ(call(scene.entry(second), "kind"), "new");
    copies = copiesOf("scripts/Enemy.lua", false);
    ASSERT_EQ(copies.size(), 1u);
    EXPECT_EQ(copies[0].identity, identity) << "still served: kept";
    EXPECT_LE(views.reads - readsBefore, 1) << "no compile: at most the one question of the new generation";

    views.put(2, "scripts/Enemy.lua", "local E = {}\nfunction E:kind() return 'newer' end\nreturn E\n");
    views.gen++;
    const Entity third = scene.add("scripts/Enemy.lua");
    LuaBinding::createLuaScripts(&scene.scene);
    EXPECT_EQ(call(scene.entry(third), "kind"), "newer");
    EXPECT_EQ(call(scene.entry(first), "kind"), "new") << "a live instance keeps its code";
    copies = copiesOf("scripts/Enemy.lua", false);
    ASSERT_EQ(copies.size(), 1u);
    EXPECT_NE(copies[0].identity, identity) << "no view gets the old copy: dropped";
}

// every copy is named "@<path>": messages and tracebacks read path:line
TEST_F(LuaContentViewsTest, MessagesNameThePathAndLine) {
    const char* boom = "local Boom = {}\nfunction Boom.go()\n    error('boom %s')\nend\nreturn Boom\n";
    views.put(1, "shared/Boom.lua", fill(boom, "old"));
    views.put(2, "shared/Boom.lua", fill(boom, "new"));
    views.privateCopies[1]["shared/Boom.lua"] = 1;
    views.put(1, "probe/old.lua", "return function() require('shared.Boom').go() end");
    views.put(2, "probe/new.lua", "return function() require('shared.Boom').go() end");
    views.put(2, "shared/Bad.lua", "error('bad at load')\n");
    views.put(2, "shared/Syntax.lua", "return {\n");

    for (const char* probe : {"old", "new"}) {
        const int top = lua_gettop(L);
        ASSERT_EQ(lua(std::string("Probe = require('probe.") + probe + "')"), "");
        lua_getglobal(L, "Probe");
        ASSERT_NE(LuaBinding::pcallWithTraceback(L, 0, 0), LUA_OK);
        const std::string message = LuaBinding::getLuaStackErrorString(L, -1);
        lua_settop(L, top);
        EXPECT_EQ(message.rfind(std::string("shared/Boom.lua:3: boom ") + probe, 0), 0u) << message;
        EXPECT_NE(message.find("stack traceback:"), std::string::npos) << message;
        EXPECT_NE(message.find("shared/Boom.lua:3: in "), std::string::npos) << message;
        EXPECT_EQ(message.find('#'), std::string::npos) << "no identity in what users read: " << message;
    }
    EXPECT_NE(lua("require('shared.Bad')").find("shared/Bad.lua:1: bad at load"), std::string::npos);
    const std::string syntax = lua("require('shared.Syntax')");
    EXPECT_NE(syntax.find("shared/Syntax.lua:"), std::string::npos) << syntax;
    EXPECT_NE(syntax.find("expected"), std::string::npos) << syntax;
}

// R19 When Mounted for a module: the instance keeps its table and data, takes the new copy's code
// (source or bytecode) and view; a copy that does not compile keeps the old code
TEST_F(LuaContentViewsTest, ReloadForContentChangeKeepsTheModulesState) {
    putB(views);
    const char* menu = R"(
local Menu = { visits = 0 }
function Menu.title() return '%s' end
function Menu.b() return require('shared.B').v end
return Menu
)";
    const std::string v1 = fill(menu, "menu v1");
    const std::string v2 = fill(menu, "menu v2");
    const std::string v3 = fill(menu, "menu v3");
    views.put(1, "shared/Menu.lua", v1);
    views.put(1, "probe/game.lua", R"(
local Menu = require('shared.Menu')
GameMenu = Menu
return { title = function() return Menu.title() end, again = function() return require('shared.Menu') end }
)");
    ASSERT_EQ(lua("Game = require('probe.game'); GameMenu.visits = 5"), "");
    EXPECT_EQ(text("GameMenu.b()"), "one") << "bundle 1's copy requires in view 1";

    // a newer base brings another Menu
    views.put(2, "shared/Menu.lua", v2);
    views.gen++;
    std::vector<lua_reload::Report> reports;
    LuaBinding::reloadForContentChange({"shared/Menu.lua"}, reports);
    ASSERT_EQ(reports.size(), 1u);
    EXPECT_FALSE(reports[0].keptOld) << reports[0].error;
    EXPECT_EQ(reports[0].instances, 1);
    EXPECT_EQ(text("Game.title()"), "menu v2");
    EXPECT_EQ(text("GameMenu.visits"), "5");
    EXPECT_EQ(text("GameMenu.b()"), "two") << "the new code requires in its copy's view";
    EXPECT_TRUE(truth("Game.again() == GameMenu"));
    auto copies = copiesOf("shared/Menu.lua", true);
    ASSERT_EQ(copies.size(), 1u);
    EXPECT_EQ(copies[0].chunkView, 2);

    // a copy that does not compile
    views.put(2, "shared/Menu.lua", "return {\n");
    views.gen++;
    reports.clear();
    LuaBinding::reloadForContentChange({"shared/Menu.lua"}, reports);
    ASSERT_EQ(reports.size(), 1u);
    EXPECT_TRUE(reports[0].keptOld);
    EXPECT_EQ(reports[0].error.rfind("shared/Menu.lua:", 0), 0u) << reports[0].error;
    EXPECT_EQ(text("Game.title()"), "menu v2");

    // bytecode
    views.put(2, "shared/Menu.lua", bytecode(v3, "shared/Menu.lua"));
    views.gen++;
    reports.clear();
    LuaBinding::reloadForContentChange({"shared/Menu.lua"}, reports);
    ASSERT_EQ(reports.size(), 1u);
    EXPECT_FALSE(reports[0].keptOld) << reports[0].error;
    EXPECT_EQ(text("Game.title()"), "menu v3");
    EXPECT_EQ(text("GameMenu.visits"), "5");
    EXPECT_EQ(text("GameMenu.b()"), "two");
}

// a copy other views still get is not reloaded: the views that changed load theirs at their next
// require, and what they hold of the old one stays
TEST_F(LuaContentViewsTest, ReloadKeepsACopyOtherViewsStillUse) {
    views.put(0, "shared/Shared.lua", SHARED_OLD);
    views.put(1, "probe/old.lua", PROBE);
    views.put(2, "probe/new.lua", PROBE);
    ASSERT_EQ(lua("ProbeOld = require('probe.old'); ProbeNew = require('probe.new')"), "");
    ASSERT_TRUE(truth("ProbeOld.shared == ProbeNew.shared"));

    // bundle 2 brings a Shared bundle 1 is broken against: bundle 1 keeps base's copy
    views.put(2, "shared/Shared.lua", SHARED_NEW);
    views.privateCopies[1]["shared/Shared.lua"] = 0;
    views.gen++;
    std::vector<lua_reload::Report> reports;
    LuaBinding::reloadForContentChange({"shared/Shared.lua"}, reports);
    ASSERT_EQ(reports.size(), 1u);
    EXPECT_FALSE(reports[0].keptOld);
    EXPECT_EQ(reports[0].instances, 0);
    EXPECT_FALSE(reports[0].warnings.empty());

    EXPECT_TRUE(truth("ProbeOld.again() == ProbeOld.shared and ProbeOld.shared.oldName() == 'old'"));
    EXPECT_TRUE(truth("ProbeNew.shared.oldName ~= nil")) << "what it holds stays";
    EXPECT_TRUE(truth("ProbeNew.again() ~= ProbeOld.shared and ProbeNew.again().newName() == 'new'"));
}

// R19 When Mounted for attached scripts: the instances whose scene's view gets another copy take
// its code and keep their fields; an old scene's own copy is left alone
TEST_F(LuaContentViewsTest, ReloadForContentChangeReloadsAttachedScripts) {
    const char* enemy = "local E = {}\nfunction E:kind() return '%s' end\nreturn E\n";
    views.put(1, "scripts/Enemy.lua", fill(enemy, "old"));
    views.put(2, "scripts/Enemy.lua", fill(enemy, "new"));
    views.privateCopies[1]["scripts/Enemy.lua"] = 1;
    views.scenes[9101] = 1;
    views.scenes[9102] = 2;
    TestScene oldScene(9101);
    TestScene newScene(9102);
    const Entity oldEntity = oldScene.add("scripts/Enemy.lua");
    const Entity newEntity = newScene.add("scripts/Enemy.lua");
    LuaBinding::createLuaScripts(&oldScene.scene);
    LuaBinding::createLuaScripts(&newScene.scene);
    expose(newScene.entry(newEntity), "NewEnemy");
    ASSERT_EQ(lua("NewEnemy.hp = 7; EnemyHolder = { target = NewEnemy }"), "");

    views.put(2, "scripts/Enemy.lua", fill(enemy, "newer"));
    views.gen++;
    std::vector<lua_reload::Report> reports;
    LuaBinding::reloadForContentChange({"scripts/Enemy.lua"}, reports);
    ASSERT_EQ(reports.size(), 1u);
    EXPECT_FALSE(reports[0].keptOld) << reports[0].error;
    EXPECT_EQ(reports[0].instances, 1);
    EXPECT_EQ(call(newScene.entry(newEntity), "kind"), "newer");
    EXPECT_EQ(text("NewEnemy.hp"), "7");
    EXPECT_TRUE(truth("EnemyHolder.target == NewEnemy"));
    EXPECT_EQ(call(oldScene.entry(oldEntity), "kind"), "old");

    // a later instance of the new scene compiles nothing: the reload kept its chunk
    const Entity later = newScene.add("scripts/Enemy.lua");
    const int readsBefore = views.reads;
    LuaBinding::createLuaScripts(&newScene.scene);
    EXPECT_EQ(call(newScene.entry(later), "kind"), "newer");
    EXPECT_EQ(views.reads, readsBefore);

    // a copy that does not compile keeps the old code
    views.put(2, "scripts/Enemy.lua", "local E = {\n");
    views.gen++;
    reports.clear();
    LuaBinding::reloadForContentChange({"scripts/Enemy.lua"}, reports);
    ASSERT_EQ(reports.size(), 1u);
    EXPECT_TRUE(reports[0].keptOld);
    EXPECT_EQ(call(newScene.entry(newEntity), "kind"), "newer");
}

namespace {
    // Shared Script Modules (#565) on for one test, off again whatever happens
    struct SharedScriptModulesOn {
        SharedScriptModulesOn() { LuaBinding::setSharedScriptModules(true); }
        ~SharedScriptModulesOn() { LuaBinding::setSharedScriptModules(false); }
        SharedScriptModulesOn(const SharedScriptModulesOn&) = delete;
        SharedScriptModulesOn& operator=(const SharedScriptModulesOn&) = delete;
    };
}

// Shared Script Modules with views: one module per copy. The attached scripts of a view and a
// require() of the same copy share it, two copies of the file are two modules, each run once; a
// content change's reload moves the instances to the new copy's module, which require() returns
TEST_F(LuaContentViewsTest, SharedScriptModulesArePerCopy) {
    SharedScriptModulesOn on;
    const char* enemy = R"(
EnemyLoads = (EnemyLoads or 0) + 1
local E = { kindName = '%s' }
function E:kind() return E.kindName end
function E:same() return rawequal(require('scripts.Enemy'), E) and rawequal(package.loaded['scripts.Enemy'], E) end
return E
)";
    views.put(1, "scripts/Enemy.lua", fill(enemy, "old"));
    views.put(2, "scripts/Enemy.lua", fill(enemy, "new"));
    views.privateCopies[1]["scripts/Enemy.lua"] = 1;
    views.put(1, "probe/old.lua", "return require('scripts.Enemy')");
    views.scenes[9101] = 1;
    views.scenes[9102] = 2;

    // a require of the old copy before its scene's script: the script takes that module
    ASSERT_EQ(lua("ProbeOld = require('probe.old')"), "");
    TestScene oldScene(9101);
    TestScene newScene(9102);
    const Entity oldEntity = oldScene.add("scripts/Enemy.lua");
    const Entity newEntity = newScene.add("scripts/Enemy.lua");
    const Entity newEntity2 = newScene.add("scripts/Enemy.lua");
    LuaBinding::createLuaScripts(&oldScene.scene);
    LuaBinding::createLuaScripts(&newScene.scene);

    EXPECT_EQ(text("EnemyLoads"), "2") << "one run per copy";
    EXPECT_EQ(call(oldScene.entry(oldEntity), "kind"), "old");
    EXPECT_EQ(call(newScene.entry(newEntity), "kind"), "new");
    EXPECT_EQ(call(newScene.entry(newEntity2), "kind"), "new");
    for (const ScriptEntry* entry : {&oldScene.entry(oldEntity), &newScene.entry(newEntity), &newScene.entry(newEntity2)})
        EXPECT_EQ(call(*entry, "same"), "true") << "the attached script's module is its view's require()";
    EXPECT_EQ(text("ProbeOld.kindName"), "old");
    EXPECT_TRUE(truth("require('scripts.Enemy') ~= ProbeOld and require('scripts.Enemy').kindName == 'new'"))
        << "code of no bundle gets the newest copy's module";
    expose(oldScene.entry(oldEntity), "OldEnemy");
    expose(newScene.entry(newEntity), "NewEnemy");
    expose(newScene.entry(newEntity2), "NewEnemy2");
    EXPECT_TRUE(truth("rawget(require('scripts.Enemy'), 'gameObject') == nil and rawget(ProbeOld, 'gameObject') == nil"))
        << "an instance's engine members stay out of the shared module";
    ASSERT_EQ(lua("NewEnemy.hp = 7"), "");

    // a newer base: the new scene's instances take its code and its module, still require()'s
    views.put(2, "scripts/Enemy.lua", fill(enemy, "newer"));
    views.gen++;
    std::vector<lua_reload::Report> reports;
    LuaBinding::reloadForContentChange({"scripts/Enemy.lua"}, reports);
    ASSERT_FALSE(reports.empty());
    for (const lua_reload::Report& report : reports) EXPECT_FALSE(report.keptOld) << report.error;
    EXPECT_EQ(call(newScene.entry(newEntity), "kind"), "newer");
    EXPECT_EQ(call(newScene.entry(newEntity2), "kind"), "newer");
    // (a function of the new code names the new run's table: the class is compared by its members)
    EXPECT_TRUE(truth("rawequal(NewEnemy.kind, require('scripts.Enemy').kind) and rawequal(NewEnemy2.kind, NewEnemy.kind)"))
        << "the instances share the module require() returns";
    EXPECT_EQ(text("NewEnemy.hp"), "7");
    EXPECT_EQ(call(oldScene.entry(oldEntity), "kind"), "old");
    EXPECT_TRUE(truth("rawequal(OldEnemy.kind, ProbeOld.kind) and ProbeOld.kindName == 'old'")) << "the old copy's module is left alone";
}

// #1010 with views: Shared Script Modules off, an attached script and require() of the same copy
// are two states, said once and by the file's path; a require of another copy of the path is not
// the attached one's
TEST_F(LuaContentViewsTest, AttachedCopyRequiredWarnsOnce) {
    const char* enemy = "local E = { kindName = '%s' }\nfunction E:kind() return E.kindName end\nreturn E\n";
    views.put(1, "scripts/Enemy.lua", fill(enemy, "old"));
    views.put(2, "scripts/Enemy.lua", fill(enemy, "new"));
    views.privateCopies[1]["scripts/Enemy.lua"] = 1;
    views.put(1, "probe/old.lua", "return require('scripts.Enemy')");
    views.scenes[9102] = 2;
    const std::string warning = "scripts/Enemy.lua is attached to a GameObject and also loaded with require()";
    test::TestSystem::get().clearLogs();

    TestScene newScene(9102);
    const Entity entity = newScene.add("scripts/Enemy.lua");
    LuaBinding::createLuaScripts(&newScene.scene);
    EXPECT_EQ(call(newScene.entry(entity), "kind"), "new");
    ASSERT_EQ(lua("ProbeOld = require('probe.old')"), "");
    EXPECT_EQ(text("ProbeOld.kindName"), "old");
    EXPECT_EQ(test::TestSystem::get().countLogs(D_LOG_WARN, warning), 0u) << "another copy of the path";

    ASSERT_EQ(lua("Newest = require('scripts.Enemy')"), "");
    EXPECT_EQ(text("Newest.kindName"), "new");
    EXPECT_EQ(test::TestSystem::get().countLogs(D_LOG_WARN, warning), 1u) << "the attached copy required";
    ASSERT_EQ(lua("Newest = require('scripts.Enemy')"), "");
    EXPECT_EQ(test::TestSystem::get().countLogs(D_LOG_WARN, warning), 1u) << "once, not per call";
}

}  // namespace LuaContentViewsTest_cpp
