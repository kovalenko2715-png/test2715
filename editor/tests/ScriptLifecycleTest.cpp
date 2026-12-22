// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT
//
// The script lifecycle (script-lifecycle spec 11): init / onEnable / start / onDisable / onDestroy
// and the application messages for Lua and C++ scripts with exact execution orders, enabling
// scripts, activation, destroy, scene unload, quit; getScript and the GameObject finds; events
// (Unregister*, remove/has, the Event class); reserved members.

#include "ScriptTestHarness.h"
#include "support/EditorTestSupport.h"

#include "Log.h"
#include "script/ScriptBase.h"
#include "script/ScriptMessages.h"
#include "component/CameraComponent.h"
#include "object/GameObject.h"
#include "pixelart/ScreenTransition.h"
#include "script/LuaReload.h"
#include "test/TestRunner.h"

#include <algorithm>
#include <cstring>

namespace ScriptLifecycleTest_cpp {

using namespace jasperengine;
using namespace jasperengine::scripttest;

namespace {

    class ScriptLifecycleTest : public ScriptTest {};

    // ---- C++ scripts, filled in by hand as the generated factory does ----

    std::vector<std::string> scriptLifecycleCppLog;

    class CppLogger : public ScriptBase {
    public:
        CppLogger(Scene* scene, Entity entity) : ScriptBase(scene, entity) {}
        std::string tag() const { return scene->getEntityName(entity) + suffix; }
        std::string suffix = "1";
        void init() override { scriptLifecycleCppLog.push_back("init" + tag()); }
        void start() override { scriptLifecycleCppLog.push_back("start" + tag()); }
        void onEnable() override { scriptLifecycleCppLog.push_back("enable" + tag()); }
        void onDisable() override { scriptLifecycleCppLog.push_back("disable" + tag()); }
        void onDestroy() override { scriptLifecycleCppLog.push_back("destroy" + tag()); }
        void onApplicationQuit() override { scriptLifecycleCppLog.push_back("quit" + tag()); }
    };

    class CppPlain : public ScriptBase {
    public:
        CppPlain(Scene* scene, Entity entity) : ScriptBase(scene, entity) {}
    };

    class CppPartial : public ScriptBase {
    public:
        CppPartial(Scene* scene, Entity entity) : ScriptBase(scene, entity) {}
        void onEnable() override {}
        void onApplicationPause(bool) override {}
    };

    // the GameObject wrapper kind of C++ script (not a ScriptBase)
    class CppWrapper {
    public:
        CppWrapper(Scene*, Entity) {}
        void init() {}
    };

    // every message is a candidate for a ScriptBase (overrides, possibly private, are learned
    // when sent: CppOverridesLearnedWhenSent)
    static_assert(ScriptMessages::cppMask<CppPlain>() == ScriptMessages::cppMask<CppPartial>(), "no member is named");
    static_assert(ScriptMessages::cppMask<CppPlain>() & scriptMessageBit(ScriptMessage::Init), "a candidate");
    static_assert(ScriptMessages::cppMask<CppWrapper>() == 0, "not a ScriptBase: no messages");

    std::string scriptLifecycleJoined(const std::vector<std::string>& lines) {
        std::string text;
        for (const std::string& line : lines) text += (text.empty() ? "" : " ") + line;
        return text;
    }

    template<class T>
    T* addCppScript(Scene* scene, Entity e, const std::string& className, bool enabled = true) {
        ScriptEntry entry;
        entry.type = ScriptType::CPP;
        entry.className = className;
        entry.enabled = enabled;
        T* script = new T(scene, e);
        entry.instance = script;
        entry.cppScript = ScriptMessages::asScriptBase(script);
        entry.cppMessageMask = ScriptMessages::cppMask<T>();
        if (ScriptComponent* scripts = scene->findComponent<ScriptComponent>(e)) {
            scripts->scripts.push_back(entry);
        } else {
            ScriptComponent component;
            component.scripts.push_back(entry);
            scene->addComponent<ScriptComponent>(e, component);
        }
        return script;
    }

    void scriptLifecycleDeleteCppScripts(Scene* scene) {
        auto scripts = scene->getComponentArray<ScriptComponent>();
        for (size_t i = 0; i < scripts->size(); i++) {
            for (ScriptEntry& entry : scripts->getComponentFromIndex(i).scripts) {
                if (entry.type == ScriptType::CPP && entry.cppScript) {
                    ScriptRuntime::forgetInstance(entry.instance);
                    delete entry.cppScript;
                    entry.cppScript = nullptr;
                    entry.instance = nullptr;
                }
            }
        }
    }

}

// 1. all init, then all onEnable (pre-order, component order); start at the next frame's start
// point, before the first update
TEST_F(ScriptLifecycleTest, LoadOrderInitThenEnableThenStartBeforeUpdate) {
    writeLogger("L1");
    writeLogger("L2");
    Scene* scene = newScene();
    const Entity a = entity(scene, "A");
    const Entity b = entity(scene, "B", a);
    addScript(scene, a, "L1");
    addScript(scene, a, "L2");
    addScript(scene, b, "L1");
    addScript(scene, b, "L2");

    LuaBinding::initializeLuaScripts(scene);
    EXPECT_EQ(takeLog(), "initA1 initA2 initB1 initB2 enableA1 enableA2 enableB1 enableB2");
    EXPECT_TRUE(ScriptRuntime::hasStarted(scene));

    frame();
    EXPECT_EQ(takeLog(), "startA1 startA2 startB1 startB2 updateA1 updateA2 updateB1 updateB2");
    frame();
    EXPECT_EQ(takeLog(), "") << "start runs once";
    (void)b;
}

TEST_F(ScriptLifecycleTest, PrivatePreviewStartsLeaveOtherScenesQueued) {
    writeLogger("L1");
    Scene* live = newScene();
    addScript(live, entity(live, "Live"), "L1");
    Scene* preview = newScene();
    addScript(preview, entity(preview, "Preview"), "L1");
    LuaBinding::initializeLuaScripts(live);
    LuaBinding::initializeLuaScripts(preview);
    EXPECT_EQ(takeLog(), "initLive1 enableLive1 initPreview1 enablePreview1");

    ScriptRuntime::flushStarts(preview);
    EXPECT_EQ(takeLog(), "startPreview1");
    ScriptRuntime::flushStarts(preview);
    EXPECT_EQ(takeLog(), "") << "a private start runs once";
    ScriptRuntime::flushStarts();
    EXPECT_EQ(takeLog(), "startLive1") << "the normal frame still starts its pending scene";
}

TEST_F(ScriptLifecycleTest, PrivatePreviewInvalidatesOnlyItsSavedScriptChunk) {
    writeScript("PreviewCache", "return {init = function() log[#log + 1] = 'preview-old' end}");
    writeScript("OtherCache", "return {init = function() log[#log + 1] = 'other-old' end}");
    Scene* first = newScene();
    addScript(first, entity(first, "First"), "PreviewCache");
    addScript(first, entity(first, "Other"), "OtherCache");
    LuaBinding::initializeLuaScripts(first);
    EXPECT_EQ(takeLog(), "preview-old other-old");
    LuaBinding::cleanupLuaScripts(first);

    writeScript("PreviewCache", "return {init = function() log[#log + 1] = 'preview-new' end}");
    writeScript("OtherCache", "return {init = function() log[#log + 1] = 'other-new' end}");
    LuaBinding::invalidateScriptChunk("PreviewCache.lua");
    LuaBinding::invalidateScriptChunk("not-cached.lua");
    Scene* second = newScene();
    addScript(second, entity(second, "Second"), "PreviewCache");
    addScript(second, entity(second, "Other"), "OtherCache");
    LuaBinding::initializeLuaScripts(second);
    EXPECT_EQ(takeLog(), "preview-new other-old") << "a preview refreshes only its own saved script";
}

TEST_F(ScriptLifecycleTest, PrivatePreviewModulesPersistOnlyWithinTheirOwnScratch) {
    writeScript("PreviewModuleCounter", "return {n = 0}");
    EXPECT_EQ(lua("local m = require('PreviewModuleCounter'); m.n = 41; return m.n"), "41");
    const int first = LuaBinding::createPreviewModuleCache();
    const int second = LuaBinding::createPreviewModuleCache();
    EXPECT_FALSE(LuaBinding::isPreviewContext());
    EXPECT_LT(LuaBinding::getPreviewContextKey(), 0);
    {
        LuaBinding::ScopedModuleCache cache(first);
        EXPECT_TRUE(LuaBinding::isPreviewContext());
        EXPECT_EQ(LuaBinding::getPreviewContextKey(), first);
        EXPECT_EQ(lua("return package.loaded == debug.getregistry()._LOADED and require('math') == math"), "true");
        EXPECT_EQ(lua("local m = require('PreviewModuleCounter'); m.n = m.n + 1; return m.n"), "1");
        {
            LuaBinding::ScopedModuleCache nested(second);
            EXPECT_EQ(LuaBinding::getPreviewContextKey(), second);
            EXPECT_EQ(lua("local m = require('PreviewModuleCounter'); m.n = m.n + 1; return m.n"), "1");
        }
        EXPECT_TRUE(LuaBinding::isPreviewContext());
        EXPECT_EQ(LuaBinding::getPreviewContextKey(), first);
        EXPECT_EQ(lua("return require('PreviewModuleCounter').n"), "1");
    }
    EXPECT_FALSE(LuaBinding::isPreviewContext());
    EXPECT_LT(LuaBinding::getPreviewContextKey(), 0);
    EXPECT_EQ(lua("return require('PreviewModuleCounter').n"), "41");
    {
        LuaBinding::ScopedModuleCache cache(first);
        EXPECT_EQ(lua("local m = require('PreviewModuleCounter'); m.n = m.n + 1; return m.n"), "2");
    }
    EXPECT_EQ(lua("return require('PreviewModuleCounter').n"), "41");
    LuaBinding::releaseLuaRef(first);
    LuaBinding::releaseLuaRef(second);
}

TEST_F(ScriptLifecycleTest, PrivatePreviewRestoresPackageLoadedAliasIndependently) {
    lua_getglobal(L(), "package");
    lua_getfield(L(), -1, "loaded");
    const int originalAlias = luaL_ref(L(), LUA_REGISTRYINDEX);
    lua_pop(L(), 1);
    EXPECT_EQ(lua("package.loaded = {keep_alias = true}; return package.loaded == debug.getregistry()._LOADED"), "false");
    const int cache = LuaBinding::createPreviewModuleCache();
    {
        LuaBinding::ScopedModuleCache scope(cache);
        EXPECT_EQ(lua("return package.loaded == debug.getregistry()._LOADED"), "true");
        EXPECT_EQ(lua("package = {loaded = {discard = true}}; return package.loaded.discard"), "true");
    }
    EXPECT_EQ(lua("return package.loaded.keep_alias and package.loaded ~= debug.getregistry()._LOADED"), "true");
    lua_getglobal(L(), "package");
    lua_rawgeti(L(), LUA_REGISTRYINDEX, originalAlias);
    lua_setfield(L(), -2, "loaded");
    lua_pop(L(), 1);
    LuaBinding::releaseLuaRef(originalAlias);
    LuaBinding::releaseLuaRef(cache);
}

TEST_F(ScriptLifecycleTest, PrivatePreviewGlobalsDoNotRebindCachedLiveScripts) {
    writeScript("PreviewGlobalRequired", "previewRequired = (previewRequired or 0) + 1; return {n = previewRequired}");
    writeScript("PreviewGlobalState", R"(
previewCreated = (previewCreated or 0) + 1
local required = require('PreviewGlobalRequired')
assert(require('_G') == _G)
local M = {}
function M:init()
    previewN = (previewN or 0) + 1
    _G.previewExplicit = (_G.previewExplicit or 0) + 1
    self.seen = previewN
    self.created = previewCreated
    self.explicit = _G.previewExplicit
    self.required = required.n
    if previewN == 1 then
        assert(require('math') == math and require('package') == package)
        self.initialRandom = math.random(1, 1000000)
        math.randomseed(17, 29)
        self.seededRandom = math.random(1, 1000000)
        package.path = 'private-preview-path'
        package.searchers.previewPrivateMarker = true
        package.preload.previewPrivateMarker = true
    end
end
return M
)");
    EXPECT_EQ(lua("previewN = 40; previewCreated = 70; previewExplicit = 50; previewRequired = 60"), "");
    auto observed = [&](Scene* scene, Entity e, const char* field) {
        const ScriptEntry& entry = scene->getComponent<ScriptComponent>(e).scripts.front();
        EXPECT_NE(entry.instance, nullptr);
        if (!entry.instance) return 0;
        const int top = lua_gettop(L());
        lua_rawgeti(L(), LUA_REGISTRYINDEX, static_cast<int>(reinterpret_cast<intptr_t>(entry.instance)));
        lua_getfield(L(), -1, field);
        EXPECT_TRUE(lua_isinteger(L(), -1)) << field;
        const int value = static_cast<int>(lua_tointeger(L(), -1));
        lua_settop(L(), top);
        return value;
    };
    Scene* live = newScene();
    const Entity liveEntity = entity(live, "Live");
    addScript(live, liveEntity, "PreviewGlobalState");
    LuaBinding::initializeLuaScripts(live);
    EXPECT_EQ(observed(live, liveEntity, "seen"), 41);
    EXPECT_EQ(observed(live, liveEntity, "created"), 71);
    EXPECT_EQ(observed(live, liveEntity, "explicit"), 51);
    EXPECT_EQ(observed(live, liveEntity, "required"), 61);

    const std::string packagePath = lua("return package.path");
    const std::string expectedRandom = lua("math.randomseed(13579, 24680); local a = math.random(1, 1000000); return a .. ',' .. math.random(1, 1000000)");
    EXPECT_EQ(lua("math.randomseed(13579, 24680)"), "");
    std::string actualRandom;
    int initialRandom = 0;
    int seededRandom = 0;
    for (int sample = 0; sample < 2; sample++) {
        Scene* preview = newScene();
        const Entity e = entity(preview, "Preview");
        addScript(preview, e, "PreviewGlobalState");
        const int cache = LuaBinding::createPreviewModuleCache();
        {
            LuaBinding::ScopedModuleCache scope(cache);
            LuaBinding::initializeLuaScripts(preview);
            EXPECT_EQ(observed(preview, e, "seen"), 1);
            EXPECT_EQ(observed(preview, e, "created"), 1);
            EXPECT_EQ(observed(preview, e, "explicit"), 1);
            EXPECT_EQ(observed(preview, e, "required"), 1);
            if (sample == 0) {
                initialRandom = observed(preview, e, "initialRandom");
                seededRandom = observed(preview, e, "seededRandom");
                EXPECT_GT(initialRandom, 0);
                EXPECT_GT(seededRandom, 0);
            } else {
                EXPECT_EQ(observed(preview, e, "initialRandom"), initialRandom);
                EXPECT_EQ(observed(preview, e, "seededRandom"), seededRandom);
            }
            // The ordinary VM and a previously initialized script keep their live state.
            EXPECT_EQ(lua("return previewN .. ',' .. previewCreated .. ',' .. previewExplicit .. ',' .. previewRequired"), "41,71,51,61");
            LuaBinding::cleanupLuaScripts(preview);
        }
        LuaBinding::releaseLuaRef(cache);
        actualRandom += (sample ? "," : "") + lua("return math.random(1, 1000000)");
        EXPECT_EQ(lua("return package.path"), packagePath);
        EXPECT_EQ(lua("return package.searchers.previewPrivateMarker == nil and package.preload.previewPrivateMarker == nil"), "true");
    }
    EXPECT_EQ(actualRandom, expectedRandom) << "preview randomseed/random calls leave the live RNG stream unchanged";
    Scene* nextLive = newScene();
    const Entity nextEntity = entity(nextLive, "NextLive");
    addScript(nextLive, nextEntity, "PreviewGlobalState");
    LuaBinding::initializeLuaScripts(nextLive);
    EXPECT_EQ(observed(nextLive, nextEntity, "seen"), 42);
    EXPECT_EQ(observed(nextLive, nextEntity, "created"), 72);
    EXPECT_EQ(observed(nextLive, nextEntity, "explicit"), 52);
    EXPECT_EQ(observed(nextLive, nextEntity, "required"), 61);
    EXPECT_EQ(lua("previewN = nil; previewCreated = nil; previewExplicit = nil; previewRequired = nil"), "");
}

// 2. a disabled script: init runs (Unity Awake), onEnable / start / onUpdate do not until enabled
TEST_F(ScriptLifecycleTest, DisabledScriptInitsButWaitsForEnabled) {
    writeLogger("L1");
    Scene* scene = newScene();
    const Entity x = entity(scene, "X");
    addScript(scene, x, "L1", false);
    setScene("testScene", scene);

    LuaBinding::initializeLuaScripts(scene);
    EXPECT_EQ(takeLog(), "initX1");
    frame();
    EXPECT_EQ(takeLog(), "") << "no start, and the registered onUpdate is skipped while disabled";

    EXPECT_EQ(lua("local s = GameObject(testScene, " + std::to_string(x) + "):getScript('L1'); "
                  "local before = s.enabled; s.enabled = true; return tostring(before) .. ' ' .. tostring(s.enabled)"), "false true");
    EXPECT_EQ(takeLog(), "enableX1");
    frame();
    EXPECT_EQ(takeLog(), "startX1 updateX1");

    lua("GameObject(testScene, " + std::to_string(x) + "):getScript('L1').enabled = false");
    EXPECT_EQ(takeLog(), "disableX1");
    lua("GameObject(testScene, " + std::to_string(x) + "):getScript('L1').enabled = false");
    EXPECT_EQ(takeLog(), "") << "the same value: nothing";
    lua("GameObject(testScene, " + std::to_string(x) + "):getScript('L1').enabled = true");
    frame();
    EXPECT_EQ(takeLog(), "enableX1") << "start ran already";
}

// 3. inactive at load: no init; activation calls init and onEnable synchronously, deactivating the
// parent disables the children in pre-order, reactivating enables (init once)
TEST_F(ScriptLifecycleTest, InactiveObjectInitsOnFirstActivation) {
    writeLogger("L1");
    Scene* scene = newScene();
    const Entity p = entity(scene, "P", NULL_ENTITY, false);
    const Entity c = entity(scene, "C", p);
    addScript(scene, p, "L1");
    addScript(scene, c, "L1");
    setScene("testScene", scene);
    const std::string go = "GameObject(testScene, " + std::to_string(p) + ")";

    LuaBinding::initializeLuaScripts(scene);
    EXPECT_EQ(takeLog(), "");
    EXPECT_EQ(lua("return tostring(GameObject(testScene, " + std::to_string(c) + "):getScript('L1') ~= nil)"), "true")
        << "instances exist on inactive objects";

    lua(go + ":setActive(true)");
    EXPECT_EQ(takeLog(), "initP1 initC1 enableP1 enableC1");
    lua(go + ":setActive(false)");
    EXPECT_EQ(takeLog(), "disableP1 disableC1");
    lua(go + ":setActive(true)");
    EXPECT_EQ(takeLog(), "enableP1 enableC1");
    frame();
    EXPECT_EQ(takeLog(), "startP1 startC1 updateP1 updateC1");

    // the child alone; then reparenting under an inactive object deactivates it
    scene->setEntityActive(c, false);
    EXPECT_EQ(takeLog(), "disableC1");
    scene->setEntityActive(c, true);
    EXPECT_EQ(takeLog(), "enableC1");
    const Entity off = entity(scene, "Off", NULL_ENTITY, false);
    scene->addEntityChild(off, c, false);
    EXPECT_EQ(takeLog(), "disableC1");
    scene->addEntityChild(p, c, false);
    EXPECT_EQ(takeLog(), "enableC1");
}

// 4. a script disabling itself in onEnable: onDisable right after; no start
TEST_F(ScriptLifecycleTest, DisablingItselfInOnEnable) {
    writeLogger("L1", "function M:onEnable() log[#log + 1] = 'enable' .. tag(self); self.enabled = false end\n");
    Scene* scene = newScene();
    const Entity x = entity(scene, "X");
    addScript(scene, x, "L1");

    LuaBinding::initializeLuaScripts(scene);
    EXPECT_EQ(takeLog(), "initX1 enableX1 disableX1");
    frame();
    EXPECT_EQ(takeLog(), "") << "not active and enabled at the start point";
}

// 5. destroy: onDisable then onDestroy at the end of the frame; a never-active object gets neither
TEST_F(ScriptLifecycleTest, DestroyDisablesThenDestroys) {
    writeLogger("L1");
    Scene* scene = newScene();
    const Entity x = entity(scene, "X");
    const Entity y = entity(scene, "Y", NULL_ENTITY, false);
    addScript(scene, x, "L1");
    addScript(scene, y, "L1");
    setScene("testScene", scene);
    LuaBinding::initializeLuaScripts(scene);
    frame();
    clearLog();

    lua("GameObject.destroy(GameObject(testScene, " + std::to_string(x) + "))");
    EXPECT_EQ(takeLog(), "") << "deferred to the end of the frame";
    frame();
    EXPECT_EQ(takeLog(), "disableX1 destroyX1");
    EXPECT_FALSE(scene->isEntityCreated(x));

    lua("GameObject.destroyImmediate(GameObject(testScene, " + std::to_string(y) + "))");
    EXPECT_EQ(takeLog(), "") << "never active: no init, no onDestroy";
    EXPECT_FALSE(scene->isEntityCreated(y));
}

// 6. a scene load: the old scene's onDisable and onDestroy before the new scene's init
TEST_F(ScriptLifecycleTest, SceneLoadUnloadsOldScenesBeforeNewInit) {
    writeLogger("L1");
    Scene* first = newScene();
    Scene* second = newScene();
    entity(first, "A");
    entity(second, "B");
    addScript(first, first->findEntity("A"), "L1");
    addScript(second, second->findEntity("B"), "L1");
    SceneManager::registerScene(1, "First", [first]() {
        LuaBinding::initializeLuaScripts(first);
        Engine::setScene(first);
    });
    SceneManager::registerScene(2, "Second", [second]() {
        EXPECT_EQ(SceneManager::getUnloadingScenes().size(), 1u);
        LuaBinding::initializeLuaScripts(second);
        Engine::setScene(second);
    });

    ASSERT_TRUE(SceneManager::loadScene("First"));
    EXPECT_EQ(takeLog(), "initA1 enableA1");
    ASSERT_TRUE(SceneManager::loadScene("Second"));
    EXPECT_TRUE(SceneManager::isLoadPending());
    SceneManager::applyPendingLoad();
    EXPECT_EQ(takeLog(), "disableA1 destroyA1 initB1 enableB1");
    EXPECT_FALSE(ScriptRuntime::hasStarted(first));
    EXPECT_TRUE(ScriptRuntime::hasStarted(second));
    EXPECT_TRUE(SceneManager::getUnloadingScenes().empty());
    Engine::removeAllScenes();
}

// A handle kept in a module across a scene load (SceneManager.loadScene, Transition.loadScene)
// is stale once the old scene's onDestroy ran, though its Scene lives on as the editor's Play
// keeps it, and stays stale when the same Scene plays again with that GameObject's id (a game
// project on nightly-20261208: exists was true and the fields read after engine.scene_unloaded)
TEST_F(ScriptLifecycleTest, HandlesKeptAcrossASceneLoadGoStale) {
    writeScript("Keeper", "return {}\n");
    writeScript("Holder",
        "local Keeper = require('Keeper')\n"
        "local M = {}\n"
        "function M:init()\n"
        "  Keeper.go = self.gameObject\n"
        "  Keeper.base = EntityHandle(self.scene, self.entity)\n"
        "  Keeper.outline = Outline(self.scene, self.entity)\n"
        "end\n"
        "function M:onDestroy() log[#log + 1] = 'destroy' .. tostring(Keeper.go.exists) .. Keeper.go.name end\n"
        "return M\n");
    Scene* first = newScene();
    Scene* second = newScene();
    const Entity player = entity(first, "Player");
    addScript(first, player, "Holder");
    entity(second, "Other");
    // the same Scene each time, its GameObjects kept: as the editor plays a scene again
    SceneManager::registerScene(1, "First", [first]() {
        LuaBinding::cleanupLuaScripts(first);
        LuaBinding::initializeLuaScripts(first);
        Engine::setScene(first);
    });
    SceneManager::registerScene(2, "Second", [second]() {
        LuaBinding::cleanupLuaScripts(second);
        LuaBinding::initializeLuaScripts(second);
        Engine::setScene(second);
    });
    const std::string staleChecks =
        "for i, handle in ipairs(kept) do\n"
        "  assert(handle.exists == false, 'exists ' .. i)\n"
        "  assert(handle.scene == nil, 'scene ' .. i)\n"
        "  local ok, message = pcall(function() return handle.name end)\n"
        "  assert(not ok and tostring(message):find('its scene was unloaded', 1, true), 'name ' .. i .. ': ' .. tostring(message))\n"
        "  ok, message = pcall(handle.setActive, handle, false)\n"
        "  assert(not ok and tostring(message):find('its scene was unloaded', 1, true), 'setActive ' .. i .. ': ' .. tostring(message))\n"
        "end\n"
        "local ok, message = pcall(kept[1].getWorldPosition, kept[1])\n"
        "assert(not ok and tostring(message):find('its scene was unloaded', 1, true), 'getWorldPosition: ' .. tostring(message))\n"
        "ok, message = pcall(function() return kept[3].enabled end)\n"
        "assert(not ok and tostring(message):find('its scene was unloaded', 1, true), 'Outline.enabled: ' .. tostring(message))\n"
        "return 'stale'";
    const std::string keep = "local K = require('Keeper'); kept = {K.go, K.base, K.outline}; "
                             "for i, h in ipairs(kept) do assert(h.exists, 'valid ' .. i) end; return kept[1].name";

    ASSERT_TRUE(SceneManager::loadScene("First"));
    ASSERT_EQ(lua(keep), "Player");
    const GameObject cppKept(first, player);
    clearLog();

    ASSERT_TRUE(SceneManager::loadScene("Second"));
    SceneManager::applyPendingLoad();
    ASSERT_EQ(SceneManager::getCurrentSceneName(), "Second");
    EXPECT_EQ(takeLog(), "destroytruePlayer") << "valid in the unload's own onDestroy";
    ASSERT_TRUE(first->isEntityCreated(player)) << "the replaced Scene is still alive, with its data";
    EXPECT_EQ(lua(staleChecks), "stale");
    EXPECT_FALSE(cppKept.existsInLoadedScene()) << "a C++ handle (compiled scripts) too";
    EXPECT_EQ(cppKept.getLoadedScene(), nullptr);
    EXPECT_TRUE(cppKept.exists()) << "the editor's own handles into its played scene live on";

    // the same Scene again, the Player with the same id: the new init's handles work, the kept
    // ones never come back
    ASSERT_TRUE(SceneManager::loadScene("First"));
    SceneManager::applyPendingLoad();
    ASSERT_EQ(SceneManager::getCurrentSceneName(), "First");
    clearLog();
    EXPECT_EQ(lua("local K = require('Keeper'); return tostring(K.go.exists and K.go.entity == kept[1].entity) .. K.go.name"),
              "truePlayer");
    EXPECT_EQ(lua(staleChecks), "stale");
    EXPECT_FALSE(cppKept.existsInLoadedScene());
    EXPECT_TRUE(GameObject(first, player).existsInLoadedScene());

    // Transition.loadScene: valid while the transition covers the old scene, stale after the load
    ASSERT_EQ(lua(keep), "Player");
    EXPECT_EQ(lua("Transition.loadScene('Second', 'fade', 0); return tostring(kept[1].exists)"), "true");
    for (int i = 0; i < 10 && SceneManager::getCurrentSceneName() != "Second"; i++) {
        frame();
    }
    ASSERT_EQ(SceneManager::getCurrentSceneName(), "Second");
    EXPECT_EQ(takeLog(), "destroytruePlayer");
    EXPECT_EQ(lua(staleChecks), "stale");
    pixelart::ScreenTransition::stop();
    lua("kept = nil");
    Engine::removeAllScenes();
}

// A Scene object a script keeps (`self.scene` in a module, a coroutine's argument) goes stale with
// its scene as a handle does (engine/libs/luabridge3/PATCHES.md, change 12): it still answers in the
// unload's own onDestroy, then raises; a hot reload keeps its instance's live one; the persistent
// scene and an additive scene taken off screen (removeChildScene) are not unloaded; the same Scene
// played again gives a live one and the kept one stays stale
TEST_F(ScriptLifecycleTest, SceneObjectsKeptAcrossASceneLoadGoStale) {
    const std::string holder =
        "local Keeper = require('SceneKeeper')\n"
        "local M = {}\n"
        "function M:init()\n"
        "  Keeper.scene = self.scene\n"
        "  Keeper.waiting = coroutine.create(function(scene)\n"
        "    coroutine.yield()\n"
        "    return pcall(function() return scene:findEntity('Player') end)\n"
        "  end)\n"
        "  coroutine.resume(Keeper.waiting, self.scene)\n"
        "end\n"
        "function M:onDestroy() log[#log + 1] = 'destroy' .. tostring(Keeper.scene.exists) .. tostring(Keeper.scene:findEntity('Player') == self.entity) end\n"
        "function M:onReload() log[#log + 1] = 'reload' .. tostring(self.scene.exists) .. tostring(self.scene:findEntity('Player') == self.entity) end\n"
        "return M\n";
    writeScript("SceneKeeper", "return {}\n");
    writeScript("SceneHolder", holder);
    Scene* first = newScene();
    Scene* second = newScene();
    Scene* hud = newScene();
    const Entity player = entity(first, "Player");
    addScript(first, player, "SceneHolder");
    entity(second, "Other");
    entity(hud, "Hud");
    SceneManager::setPersistentSceneFactory(nullptr, nullptr);
    // the same Scene each time, its GameObjects kept: as the editor plays a scene again
    SceneManager::registerScene(1, "First", [first]() {
        LuaBinding::cleanupLuaScripts(first);
        LuaBinding::initializeLuaScripts(first);
        Engine::setScene(first);
    });
    SceneManager::registerScene(2, "Second", [second]() {
        LuaBinding::cleanupLuaScripts(second);
        LuaBinding::initializeLuaScripts(second);
        Engine::setScene(second);
    });
    SceneManager::registerScene(3, "Hud", []() {}, [hud]() { SceneManager::setScenePtr(3, hud); }, {3});
    const std::string playerId = std::to_string(player);

    ASSERT_TRUE(SceneManager::loadScene("First"));
    EXPECT_EQ(lua("local K = require('SceneKeeper'); keptScene, waiting = K.scene, K.waiting; sceneKeys = {[keptScene] = 1}; "
                  "return tostring(keptScene.exists) .. tostring(keptScene:findEntity('Player') == " + playerId + ")"),
              "truetrue");
    // a hot reload keeps the instance, and its scene
    clearLog();
    ScriptEntry& entry = first->findComponent<ScriptComponent>(player)->scripts[0];
    const lua_reload::Report report = lua_reload::reloadScript(L(), "SceneHolder.lua", holder, {{first, player, &entry}}, {});
    ASSERT_FALSE(report.keptOld) << report.error;
    EXPECT_EQ(takeLog(), "reloadtruetrue");
    // an additive scene shown, then taken off screen: not unloaded
    ASSERT_TRUE(SceneManager::addChildScene("Hud"));
    setScene("hudScene", hud);
    ASSERT_TRUE(SceneManager::removeChildScene("Hud"));
    setScene("persistentKept", SceneManager::ensurePersistentScene());

    ASSERT_TRUE(SceneManager::loadScene("Second"));
    SceneManager::applyPendingLoad();
    ASSERT_EQ(SceneManager::getCurrentSceneName(), "Second");
    EXPECT_EQ(takeLog(), "destroytruetrue") << "the Scene still answers in the unload's own onDestroy";
    ASSERT_TRUE(first->isEntityCreated(player)) << "the replaced Scene is still alive, with its data";
    EXPECT_EQ(lua(
        "local ok, message = pcall(keptScene.findEntity, keptScene, 'Player')\n"
        "assert(not ok and tostring(message):find('Scene no longer exists: it was unloaded', 1, true), 'a call: ' .. tostring(message))\n"
        "assert(keptScene.exists == false, 'exists')\n"
        "ok, message = pcall(GameObject, keptScene, " + playerId + ")\n"
        "assert(not ok and tostring(message):find('a Scene that was unloaded', 1, true), 'an argument: ' .. tostring(message))\n"
        "assert(keptScene == keptScene and sceneKeys[keptScene] == 1 and tostring(keptScene) ~= nil, 'kept, compared, a key, printed')\n"
        "local resumed, ok2, message2 = coroutine.resume(waiting)\n"
        "assert(resumed and not ok2 and tostring(message2):find('it was unloaded', 1, true), 'the coroutine: ' .. tostring(message2))\n"
        "assert(hudScene.exists and hudScene:findEntity('Hud') ~= 0, 'removeChildScene is no unload')\n"
        "assert(persistentKept.exists and persistentKept:getEntityList() ~= nil, 'the persistent scene')\n"
        "return 'ok'"), "ok");

    // the same Scene again, the Player with the same id: the new init's Scene is live
    ASSERT_TRUE(SceneManager::loadScene("First"));
    SceneManager::applyPendingLoad();
    ASSERT_EQ(SceneManager::getCurrentSceneName(), "First");
    EXPECT_EQ(lua("local K = require('SceneKeeper'); return tostring(K.scene.exists) .. tostring(K.scene:findEntity('Player') == " + playerId +
                  ") .. tostring(keptScene.exists)"),
              "truetruefalse");
    lua("keptScene, waiting, sceneKeys, hudScene, persistentKept = nil, nil, nil, nil, nil");
    Engine::removeAllScenes();
}

// 7. quit: onApplicationQuit to all, then onDisable, then onDestroy
TEST_F(ScriptLifecycleTest, QuitCallsQuitThenDisableThenDestroy) {
    writeLogger("L1");
    Scene* scene = newScene();
    addScript(scene, entity(scene, "X"), "L1");
    addScript(scene, entity(scene, "Y"), "L1", false);
    addScript(scene, entity(scene, "Z", NULL_ENTITY, false), "L1");
    LuaBinding::initializeLuaScripts(scene);
    clearLog();

    ScriptRuntime::quitAll();
    EXPECT_EQ(takeLog(), "quitX1 quitY1 disableX1 destroyX1 destroyY1")
        << "every initialized instance (enabled or not) quits; never-initialized ones get nothing";
    EXPECT_FALSE(ScriptRuntime::hasStarted(scene));
    LuaBinding::cleanupLuaScripts(scene);
    EXPECT_EQ(takeLog(), "") << "cleanup after the unload only releases";
}

// 8. application pause and focus go to the scripts of running scenes, active objects only
TEST_F(ScriptLifecycleTest, PauseAndFocusMessages) {
    writeLogger("L1");
    Scene* scene = newScene();
    addScript(scene, entity(scene, "X"), "L1", false);
    addScript(scene, entity(scene, "Y", NULL_ENTITY, false), "L1");
    LuaBinding::initializeLuaScripts(scene);
    clearLog();

    Engine::systemPause();
    EXPECT_EQ(takeLog(), "") << "not a running scene";
    Engine::systemResume();
    Engine::systemFocus(true);
    EXPECT_EQ(takeLog(), "");
    Engine::setScene(scene);
    Engine::systemPause();
    // platform-services: Unity's order, the focus is lost before the pause
    EXPECT_EQ(takeLog(), "focusfalseX1 pausetrueX1") << "enabled or not, active objects only";
    Engine::systemResume();
    EXPECT_EQ(takeLog(), "pausefalseX1");
    Engine::systemFocus(true);
    EXPECT_EQ(takeLog(), "focustrueX1");
    Engine::systemFocus(false);
    Engine::systemFocus(false);
    EXPECT_EQ(takeLog(), "focusfalseX1") << "only changes";
    EXPECT_FALSE(Engine::isFocused());
    Engine::systemFocus(true);
    EXPECT_EQ(takeLog(), "focustrueX1");
    Engine::removeAllScenes();
}

// 9. getScript family: disabled scripts are returned; children and parents, includeInactive
TEST_F(ScriptLifecycleTest, GetScriptFamily) {
    writeLogger("L1");
    writeLogger("L2");
    Scene* scene = newScene();
    const Entity r = entity(scene, "R");
    const Entity c = entity(scene, "C", r);
    const Entity i = entity(scene, "I", r, false);
    addScript(scene, r, "L1");
    addScript(scene, r, "L2", false);
    addScript(scene, c, "L1");
    addScript(scene, i, "L2");
    setScene("testScene", scene);
    LuaBinding::initializeLuaScripts(scene);
    const std::string R = "GameObject(testScene, " + std::to_string(r) + ")";
    const std::string C = "GameObject(testScene, " + std::to_string(c) + ")";
    const std::string I = std::to_string(i);

    EXPECT_EQ(lua("local s = " + R + ":getScript('L2'); return s.__name .. ' ' .. tostring(s.enabled)"), "L2 false");
    EXPECT_EQ(lua("return tostring(" + R + ":getScript('Missing'))"), "nil");
    EXPECT_EQ(lua("return #" + R + ":getScripts() .. ' ' .. #" + R + ":getScripts('L1')"), "2 1");
    EXPECT_EQ(lua("return " + R + ":getScriptInChildren('L2').entity == " + std::to_string(r)), "true") << "self first";
    EXPECT_EQ(lua("return " + R + ":getScriptInChildren('L1').entity"), std::to_string(r));
    EXPECT_EQ(lua("return #" + R + ":getScriptsInChildren('L1')"), "2");
    EXPECT_EQ(lua("return #" + R + ":getScriptsInChildren('L2') .. ' ' .. #" + R + ":getScriptsInChildren('L2', true)"), "1 2")
        << "inactive children only with includeInactive";
    EXPECT_EQ(lua("return " + C + ":getScriptInParent('L2').entity"), std::to_string(r));
    EXPECT_EQ(lua("return tostring(GameObject(testScene, " + I + "):getScriptInParent('L2').entity)"), std::to_string(r))
        << "an inactive self is skipped without includeInactive";
    EXPECT_EQ(lua("return GameObject(testScene, " + I + "):getScriptInParent('L2', true).entity"), I);
    // from a script instance (self)
    EXPECT_EQ(lua("local s = " + C + ":getScript('L1'); return s:getScriptInParent('L2').__name"), "L2");
    EXPECT_EQ(lua("local s = " + R + ":getScript('L1'); return s:getScript('L2').__name .. #s:getScripts()"), "L22");
    EXPECT_NE(luaError(R + ":getScript(1)").find("getScript: className must be a string"), std::string::npos);
    // self.gameObject is cached, isActiveAndEnabled follows both flags
    EXPECT_EQ(lua("local s = " + R + ":getScript('L1'); return tostring(s.gameObject == s.gameObject) .. ' ' .. "
                  "s.gameObject.name .. ' ' .. tostring(s.isActiveAndEnabled) .. ' ' .. tostring(" + R + ":getScript('L2').isActiveAndEnabled)"),
              "true R true false");
    EXPECT_NE(luaError(R + ":getScript('L1').gameObject = 1").find("gameObject is read-only"), std::string::npos);
    EXPECT_NE(luaError(R + ":getScript('L1').isActiveAndEnabled = true").find("isActiveAndEnabled is read-only"), std::string::npos);
}

// 10. findObjectOfType over the main scene and a layer, in Engine order; includeInactive; wrappers
TEST_F(ScriptLifecycleTest, FindObjectsOfTypeAcrossScenes) {
    writeLogger("L1");
    writeLogger("L2");
    Scene* level = newScene();
    Scene* hud = newScene();
    const Entity m = entity(level, "M");
    const Entity h = entity(hud, "H");
    const Entity hidden = entity(hud, "Hidden", NULL_ENTITY, false);
    const Entity off = entity(hud, "Off");
    addScript(level, m, "L1");
    addScript(hud, h, "L1");
    addScript(hud, h, "L2");
    addScript(hud, hidden, "L2");
    addScript(hud, off, "L2", false);
    const Entity camera = entity(hud, "Cam");
    hud->addComponent<CameraComponent>(camera, CameraComponent());
    LuaBinding::initializeLuaScripts(level);
    LuaBinding::initializeLuaScripts(hud);
    setScene("hud", hud);
    Engine::setScene(level);
    Engine::addSceneLayer(hud);

    EXPECT_EQ(lua("local s = GameObject.findObjectOfType('L1'); return s.gameObject.name .. s.entity"), "M" + std::to_string(m));
    EXPECT_EQ(lua("local list = GameObject.findObjectsOfType('L1'); return #list .. list[1].gameObject.name .. list[2].gameObject.name"), "2MH");
    EXPECT_EQ(lua("return #GameObject.findObjectsOfType('L2') .. ' ' .. #GameObject.findObjectsOfType('L2', true)"), "1 3")
        << "an inactive object and a disabled script only with includeInactive";
    EXPECT_EQ(lua("return tostring(GameObject.findObjectOfType('Nope'))"), "nil");
    EXPECT_EQ(lua("return #GameObject.findObjectsOfType('Nope')"), "0");
    EXPECT_EQ(lua("for _, c in ipairs(GameObject.findObjectsOfType('Camera')) do if c.entity == " + std::to_string(camera) +
                  " then return getmetatable(c) == getmetatable(Camera(hud, c.entity)) end end return false"), "true")
        << "a wrapper name gives that wrapper for the GameObjects with its component";
    EXPECT_NE(luaError("GameObject.findObjectOfType('GameObject')").find("not a component type"), std::string::npos);
    Engine::removeAllScenes();
    EXPECT_EQ(lua("return tostring(GameObject.findObjectOfType('L1'))"), "nil") << "running scenes only";
}

// 11. GameObject.find by name and path, findWithTag / findGameObjectsWithTag (active only)
TEST_F(ScriptLifecycleTest, FindByNamePathAndTag) {
    Scene* scene = newScene();
    const Entity root = entity(scene, "Root");
    const Entity child = entity(scene, "Child", root);
    const Entity other = entity(scene, "Other");
    const Entity otherChild = entity(scene, "Child", other, false);
    scene->setEntityTag(child, "Player");
    scene->setEntityTag(other, "Player");
    scene->setEntityTag(otherChild, "Player");
    Engine::setScene(scene);

    EXPECT_EQ(lua("return GameObject.find('Root/Child').entity"), std::to_string(child));
    EXPECT_EQ(lua("return GameObject.find('/Root/Child').entity"), std::to_string(child));
    EXPECT_EQ(lua("return tostring(GameObject.find('/Child'))"), "nil") << "a leading slash: from a root";
    EXPECT_EQ(lua("return tostring(GameObject.find('Other/Child'))"), "nil") << "inactive";
    EXPECT_EQ(lua("return GameObject.find('Child').entity"), std::to_string(child));
    EXPECT_EQ(lua("return GameObject.findWithTag('Player').entity"), std::to_string(child));
    EXPECT_EQ(lua("return #GameObject.findGameObjectsWithTag('Player')"), "2");
    EXPECT_EQ(lua("return tostring(GameObject.findWithTag('NoSuchTag'))"), "nil");
    EXPECT_TRUE(logged("Tag: NoSuchTag is not defined."));
    Engine::removeAllScenes();
}

// 12. UnregisterEngineEvent / UnregisterEvent and the event objects' remove / has
TEST_F(ScriptLifecycleTest, UnregisterEvents) {
    writeScript("U1",
        "local M = {}\n"
        "function M:init() RegisterEngineEvent(self, 'onUpdate'); self.ev = Event(); RegisterEvent(self, self.ev, 'onHit') end\n"
        "function M:onUpdate() log[#log + 1] = 'u' end\n"
        "function M:onHit(n) log[#log + 1] = 'hit' .. n end\n"
        "function M:stop() log[#log + 1] = tostring(UnregisterEngineEvent(self, 'onUpdate')) end\n"
        "function M:stopHit() log[#log + 1] = tostring(UnregisterEvent(self, self.ev, 'onHit')) end\n"
        "return M\n");
    Scene* scene = newScene();
    const Entity x = entity(scene, "X");
    addScript(scene, x, "U1");
    setScene("testScene", scene);
    LuaBinding::initializeLuaScripts(scene);
    const std::string s = "GameObject(testScene, " + std::to_string(x) + "):getScript('U1')";

    frame();
    EXPECT_EQ(takeLog(), "u");
    lua(s + ".ev:invoke(1)");
    EXPECT_EQ(takeLog(), "hit1");
    lua(s + ":stop()");
    EXPECT_EQ(takeLog(), "true");
    frame();
    EXPECT_EQ(takeLog(), "") << "unsubscribed";
    lua(s + ":stop()");
    EXPECT_EQ(takeLog(), "false") << "nothing to remove";
    lua(s + ":stopHit()");
    lua(s + ".ev:invoke(2)");
    EXPECT_EQ(takeLog(), "true");
    EXPECT_NE(luaError("UnregisterEngineEvent(" + s + ", 'onNothing')").find("Engine.onNothing not found"), std::string::npos);

    // remove / has on a FunctionSubscribe event object
    EXPECT_EQ(lua("Engine.onUpdate:add('test-tag', function() end); local had = Engine.onUpdate:has('test-tag'); "
                  "local removed = Engine.onUpdate:remove('test-tag'); "
                  "return tostring(had) .. tostring(removed) .. tostring(Engine.onUpdate:has('test-tag')) .. tostring(Engine.onUpdate:remove('test-tag'))"),
              "truetruefalsefalse");
}

// 13. Event: order, duplicates, errors isolated, owned listeners go with their owner, RegisterEvent
TEST_F(ScriptLifecycleTest, EventClass) {
    writeScript("Owner1",
        "local M = {}\n"
        "function M:init() shared:addListener(self, 'onShared'); RegisterEvent(self, shared, 'onTagged') end\n"
        "function M:onShared(v) log[#log + 1] = 'owner' .. v end\n"
        "function M:onTagged(v) log[#log + 1] = 'tagged' .. v end\n"
        "return M\n");
    lua("shared = Event()\n"
        "f1 = function(v) log[#log + 1] = 'f1:' .. v end\n"
        "f2 = function(v) log[#log + 1] = 'f2:' .. v end\n"
        "bad = function() error('boom') end\n");
    EXPECT_EQ(lua("local e = Event(); e:addListener(f1); e:addListener(bad); e:addListener(f2); e:addListener(f1); "
                  "e:invoke('a'); return e.listenerCount"), "3") << "a second add of the same function is ignored";
    EXPECT_EQ(takeLog(), "f1:a f2:a") << "the failing listener does not stop the others";
    EXPECT_TRUE(logged("boom"));
    EXPECT_EQ(lua("local e = Event(); e:addListener(f1); e:addListener(f2); local removed = e:removeListener(f1); "
                  "e:invoke('b'); return tostring(removed) .. tostring(e:removeListener(f1))"), "truefalse");
    EXPECT_EQ(takeLog(), "f2:b");
    // added during invoke: from the next one; removed during invoke: skipped at once
    lua("local e = Event(); e:addListener(function(v) log[#log + 1] = 'x' .. v; e:addListener(f2); e:removeListener(f1) end); "
        "e:addListener(f1); e:invoke('1'); e:invoke('2')");
    EXPECT_EQ(takeLog(), "x1 x2 f2:2");

    Scene* scene = newScene();
    const Entity x = entity(scene, "X");
    addScript(scene, x, "Owner1");
    setScene("testScene", scene);
    LuaBinding::initializeLuaScripts(scene);
    lua("shared:addListener(f1); shared:invoke('c')");
    EXPECT_EQ(takeLog(), "owner" "c tagged" "c f1:c");
    EXPECT_EQ(lua("return shared.listenerCount"), "3");
    lua("GameObject.destroyImmediate(GameObject(testScene, " + std::to_string(x) + "))");
    EXPECT_EQ(lua("shared:invoke('d'); return shared.listenerCount"), "1") << "the destroyed script's listeners went";
    EXPECT_EQ(takeLog(), "f1:d");
    lua("shared:removeAllListeners(); shared:invoke('e')");
    EXPECT_EQ(takeLog(), "");
    EXPECT_EQ(lua("return tostring(shared)"), "Event(0 listeners)");
    lua("shared = nil; f1 = nil; f2 = nil; bad = nil");
}

// 14. re-entrancy: a child's onEnable deactivating its parent leaves the latches paired
TEST_F(ScriptLifecycleTest, ReentrantActivationKeepsPairs) {
    writeLogger("L1");
    writeLogger("R1", "function M:onEnable() log[#log + 1] = 'enable' .. tag(self); "
                      "if not self.done then self.done = true; GameObject(self.scene, parentId):setActive(false) end end\n");
    Scene* scene = newScene();
    const Entity p = entity(scene, "P");
    const Entity c = entity(scene, "C", p);
    addScript(scene, p, "L1");
    addScript(scene, c, "R1");
    setScene("testScene", scene);
    lua("parentId = " + std::to_string(p));

    LuaBinding::initializeLuaScripts(scene);
    EXPECT_EQ(takeLog(), "initP1 initC1 enableP1 enableC1 disableP1 disableC1");
    frame();
    EXPECT_EQ(takeLog(), "") << "neither is active and enabled at the start point";
    scene->setEntityActive(p, true);
    EXPECT_EQ(takeLog(), "enableP1 enableC1");
    frame();
    EXPECT_EQ(takeLog(), "startP1 startC1 updateP1 updateC1");
    // destroy during onDisable of the same subtree: each script once
    writeLogger("D1", "function M:onDisable() log[#log + 1] = 'disable' .. tag(self); GameObject.destroyImmediate(self) end\n");
    const Entity d = entity(scene, "D", p);
    addScript(scene, d, "D1");
    ObjectManager::initializeScripts(scene, {d});
    EXPECT_EQ(takeLog(), "initD1 enableD1");
    scene->setEntityActive(p, false);
    EXPECT_EQ(takeLog(), "disableP1 disableC1 disableD1 destroyD1");
    EXPECT_FALSE(scene->isEntityCreated(d));
    (void)c;
}

// 15. C++ ScriptBase scripts: the same passes and order as Lua (test 1)
TEST_F(ScriptLifecycleTest, CppScriptsSameOrder) {
    scriptLifecycleCppLog.clear();
    Scene* scene = newScene();
    const Entity a = entity(scene, "A");
    const Entity b = entity(scene, "B", a);
    addCppScript<CppLogger>(scene, a, "CppLogger");
    addCppScript<CppLogger>(scene, a, "CppLogger")->suffix = "2";
    addCppScript<CppLogger>(scene, b, "CppLogger");
    addCppScript<CppLogger>(scene, b, "CppLogger")->suffix = "2";
    CppPlain* plain = addCppScript<CppPlain>(scene, b, "CppPlain");

    ScriptRuntime::awakeScene(scene);
    EXPECT_EQ(scriptLifecycleJoined(scriptLifecycleCppLog), "initA1 initA2 initB1 initB2 enableA1 enableA2 enableB1 enableB2");
    scriptLifecycleCppLog.clear();
    frame();
    EXPECT_EQ(scriptLifecycleJoined(scriptLifecycleCppLog), "startA1 startA2 startB1 startB2");
    scriptLifecycleCppLog.clear();

    EXPECT_TRUE(plain->isEnabled());
    plain->setEnabled(false);
    EXPECT_FALSE(plain->isEnabled());
    EXPECT_FALSE(plain->isActiveAndEnabled());
    EXPECT_EQ(plain->getScript<CppLogger>()->suffix, "1") << "getScript<T>: the first one of that class";
    EXPECT_EQ(plain->getScript<ScriptBase>(), scene->getComponent<ScriptComponent>(b).scripts[0].cppScript) << "a base class finds subclasses";
    EXPECT_EQ(plain->getScript<CppPartial>(), nullptr);

    CppLogger* first = static_cast<CppLogger*>(scene->getComponent<ScriptComponent>(a).scripts[0].cppScript);
    first->setEnabled(false);
    first->setEnabled(true);
    EXPECT_EQ(scriptLifecycleJoined(scriptLifecycleCppLog), "disableA1 enableA1");
    scriptLifecycleCppLog.clear();
    ScriptRuntime::quitAll();
    EXPECT_EQ(scriptLifecycleJoined(scriptLifecycleCppLog), "quitA1 quitA2 quitB1 quitB2 disableA1 disableA2 disableB1 disableB2 destroyA1 destroyA2 destroyB1 destroyB2");
    scriptLifecycleDeleteCppScripts(scene);
}

// 16. reserved members: a property named enabled stops the script; enabled takes booleans only
TEST_F(ScriptLifecycleTest, ReservedMembers) {
    writeLogger("L1");
    Scene* scene = newScene();
    const Entity x = entity(scene, "X");
    addScript(scene, x, "L1");
    ScriptProperty reserved;
    reserved.name = "enabled";
    reserved.type = ScriptPropertyType::Bool;
    reserved.value = true;
    scene->getComponent<ScriptComponent>(x).scripts[0].properties.push_back(reserved);
    const Entity y = entity(scene, "Y");
    addScript(scene, y, "L1");
    setScene("testScene", scene);

    LuaBinding::initializeLuaScripts(scene);
    EXPECT_EQ(scene->getComponent<ScriptComponent>(x).scripts[0].instance, nullptr);
    EXPECT_TRUE(logged("property 'enabled' uses a reserved name"));
    EXPECT_EQ(takeLog(), "initY1 enableY1");
    EXPECT_NE(luaError("GameObject(testScene, " + std::to_string(y) + "):getScript('L1').enabled = 1").find("enabled must be a boolean"),
              std::string::npos);
    // a released instance: the assignment is ignored with a warning
    lua("released = GameObject(testScene, " + std::to_string(y) + "):getScript('L1')");
    LuaBinding::cleanupLuaScripts(scene);
    clearLog();
    lua("released.enabled = true; released = nil");
    EXPECT_EQ(takeLog(), "");
    EXPECT_TRUE(logged("released or is not attached"));
}

// 9.3: deactivating itself in init during the load: no onEnable, init not called again
TEST_F(ScriptLifecycleTest, DeactivatingItselfInInit) {
    writeLogger("L1", "function M:init() log[#log + 1] = 'init' .. tag(self); self.gameObject:setActive(false) end\n");
    writeLogger("L2");
    Scene* scene = newScene();
    const Entity x = entity(scene, "X");
    addScript(scene, x, "L1");
    addScript(scene, x, "L2");
    LuaBinding::initializeLuaScripts(scene);
    EXPECT_EQ(takeLog(), "initX1") << "the object is inactive: its other scripts wait for the activation";
    scene->setEntityActive(x, true);
    EXPECT_EQ(takeLog(), "initX2 enableX1 enableX2");
}

// errors in callbacks are logged and the instance goes on; instantiate runs init and onEnable
TEST_F(ScriptLifecycleTest, ErrorsAndInstantiate) {
    writeScript("E1",
        "local M = {}\n"
        "function M:init() log[#log + 1] = 'init'; error('init failed') end\n"
        "function M:onEnable() log[#log + 1] = 'enable' end\n"
        "function M:start() log[#log + 1] = 'start'; self.copy = GameObject.instantiate(self) end\n"
        "return M\n");
    Scene* scene = newScene();
    const Entity x = entity(scene, "X");
    addScript(scene, x, "E1");
    LuaBinding::initializeLuaScripts(scene);
    EXPECT_EQ(takeLog(), "init enable");
    EXPECT_TRUE(logged("Lua init() failed for 'E1' on 'X'"));
    const ScriptState* state = ScriptRuntime::getState(scene->getComponent<ScriptComponent>(x).scripts[0].instance);
    ASSERT_NE(state, nullptr);
    EXPECT_TRUE(state->initialized);
    frame();
    EXPECT_EQ(takeLog(), "start init enable") << "the copy's init and onEnable run inside instantiate";
    frame();
    EXPECT_EQ(takeLog(), "start init enable") << "the copy starts at the next frame (and copies itself)";
}

// instantiate never returns a dead root (runtime-core spec 6.2): a copy whose init destroys it at
// once gives nil (Unity's fake null); a deferred destroy keeps it for the rest of the frame
TEST_F(ScriptLifecycleTest, InstantiateReturnsNilWhenInitDestroysTheCopy) {
    writeScript("Doomed",
        "local M = {}\n"
        "function M:init() if self.gameObject.name ~= 'X' then log[#log + 1] = 'init'; GameObject.destroyImmediate(self.gameObject) end end\n"
        "return M\n");
    Scene* scene = newScene();
    const Entity x = entity(scene, "X");
    entity(scene, "XChild", x);
    addScript(scene, x, "Doomed");
    LuaBinding::initializeLuaScripts(scene);
    setScene("testScene", scene);

    EXPECT_EQ(lua("local copy = GameObject.instantiate(GameObject(testScene, " + std::to_string(x) + "))\n"
                  "return tostring(copy)"), "nil") << "the copy destroyed itself in init";
    EXPECT_EQ(takeLog(), "init");
    EXPECT_TRUE(scene->isEntityCreated(x)) << "the original stays";
}

TEST_F(ScriptLifecycleTest, InstantiateKeepsARootDestroyedLater) {
    writeScript("Fading",
        "local M = {}\n"
        "function M:init() if self.gameObject.name ~= 'X' then GameObject.destroy(self.gameObject) end end\n"
        "return M\n");
    Scene* scene = newScene();
    const Entity x = entity(scene, "X");
    addScript(scene, x, "Fading");
    LuaBinding::initializeLuaScripts(scene);
    setScene("testScene", scene);

    EXPECT_EQ(lua("local copy = GameObject.instantiate(GameObject(testScene, " + std::to_string(x) + "))\n"
                  "return tostring(copy ~= nil and copy.name)"), "X(Clone)")
        << "a deferred destroy keeps the copy until the end of the frame";
}

TEST_F(ScriptLifecycleTest, CppInstantiateOfADestroyedCopyIsEmpty) {
    writeScript("Doomed",
        "local M = {}\n"
        "function M:init() if self.gameObject.name ~= 'X' then GameObject.destroyImmediate(self.gameObject) end end\n"
        "return M\n");
    Scene* scene = newScene();
    const Entity x = entity(scene, "X");
    addScript(scene, x, "Doomed");
    LuaBinding::initializeLuaScripts(scene);

    const GameObject copy = GameObject::instantiate(GameObject(scene, x));
    EXPECT_EQ(copy.getEntity(), NULL_ENTITY);
    EXPECT_FALSE(static_cast<bool>(copy)) << "the C++ handle tests false (Unity's null)";
    EXPECT_TRUE(static_cast<bool>(GameObject(scene, x)));
    EXPECT_FALSE(static_cast<bool>(GameObject(scene, NULL_ENTITY)));
}

// animation events (sendNamed) still go to enabled Lua scripts only
TEST_F(ScriptLifecycleTest, NamedMethodsGoToEnabledScripts) {
    writeLogger("L1", "function M:onStep(a) log[#log + 1] = 'step' .. tag(self) .. a end\n");
    writeLogger("L2", "function M:onStep(a) log[#log + 1] = 'step' .. tag(self) .. a end\n");
    Scene* scene = newScene();
    const Entity x = entity(scene, "X");
    addScript(scene, x, "L1");
    addScript(scene, x, "L2", false);
    LuaBinding::initializeLuaScripts(scene);
    clearLog();
    EXPECT_TRUE(LuaBinding::callLuaScriptMethod(scene, x, "onStep", {std::string("!")}));
    EXPECT_FALSE(LuaBinding::callLuaScriptMethod(scene, x, "missing", {}));
    EXPECT_EQ(takeLog(), "stepX1!");
    EXPECT_EQ(ScriptMessages::receivers(scene, x) & scriptMessageBit(ScriptMessage::Enable), scriptMessageBit(ScriptMessage::Enable));
    EXPECT_EQ(ScriptMessages::receivers(scene, x) & scriptMessageBit(ScriptMessage::CollisionEnter), 0u);
    EXPECT_EQ(ScriptMessages::send(scene, x, ScriptMessage::ApplicationQuit, nullptr, nullptr), 2) << "send: enabled or not";
    EXPECT_EQ(ScriptRuntime::sendMessage(scene, x, ScriptMessage::ApplicationQuit, nullptr, nullptr, DeliverRequireEnabled), 1);
    EXPECT_EQ(takeLog(), "quitX1 quitX2 quitX1");
}

// the editor's commands write the enabled flag directly: refreshEntity calls the callbacks
TEST_F(ScriptLifecycleTest, RefreshAfterDirectWrites) {
    writeLogger("L1");
    Scene* scene = newScene();
    const Entity x = entity(scene, "X");
    addScript(scene, x, "L1");
    scene->getComponent<ScriptComponent>(x).scripts[0].enabled = false;
    ScriptRuntime::refreshEntity(scene, x);
    EXPECT_EQ(takeLog(), "") << "before the scene started: nothing";
    LuaBinding::initializeLuaScripts(scene);
    EXPECT_EQ(takeLog(), "initX1");
    scene->getComponent<ScriptComponent>(x).scripts[0].enabled = true;
    ScriptRuntime::refreshEntity(scene, x);
    EXPECT_EQ(takeLog(), "enableX1");
    scene->getComponent<ScriptComponent>(x).scripts[0].enabled = false;
    ScriptRuntime::refreshEntity(scene, x);
    EXPECT_EQ(takeLog(), "disableX1");
}

// ---- review regressions ----------------------------------------------------------------------

// a script enabled during a frame (by another script's onUpdate) gets its start at the next frame
// start point, and its onUpdate only after it: Unity's "Start before the first Update"
TEST_F(ScriptLifecycleTest, EnabledMidFrameStartsBeforeItsFirstUpdate) {
    writeScript("Mgr",
        "local M = {}\n"
        "function M:init() RegisterEngineEvent(self, 'onUpdate') end\n"
        "function M:onUpdate() if not self.done then self.done = true; log[#log + 1] = 'mgr'; self:getScript('L2').enabled = true end end\n"
        "return M\n");
    writeLogger("L2");
    Scene* scene = newScene();
    const Entity x = entity(scene, "X");
    addScript(scene, x, "Mgr");
    addScript(scene, x, "L2", false);
    LuaBinding::initializeLuaScripts(scene);
    clearLog();
    frame();
    EXPECT_EQ(takeLog(), "mgr enableX2") << "no onUpdate before its start";
    frame();
    EXPECT_EQ(takeLog(), "startX2 updateX2");
}

// Owner decision 2026-12-08 (found reproducing #614): a script defining a function named like an
// engine event without registering it ran nothing, silently. Once its start has ended (the next
// frame on, or when a waiting start finishes) it is said at Info level (a strict console counting
// warnings stays clean), once per script class and Play; a registration in init, by a base class
// on the instance's behalf, late in start, a name that is no engine event and a by-name message
// (onEnable) say nothing. onBack is not scanned (#1140): one subscriber takes Back by design, so a
// script's onBack is routinely a method that subscriber calls, registered or not
TEST_F(ScriptLifecycleTest, AnEngineEventNeverRegisteredIsToldOncePerScriptClass) {
    writeScript("Forgot", "local M = {}\n"
                          "function M:onUpdate() log[#log + 1] = 'ran' end\n"
                          "function M:onHit() end\n"
                          "function M:onEnable() end\n"
                          "function M:helper() end\n"
                          "return M\n");
    writeScript("InInit", "local M = {}\n"
                          "function M:init() RegisterEngineEvent(self, 'onUpdate') end\n"
                          "function M:onUpdate() end\n"
                          "return M\n");
    writeScript("InStart", "local M = {}\n"
                           "function M:start() RegisterEngineEvent(self, 'onFixedUpdate') end\n"
                           "function M:onFixedUpdate() end\n"
                           "return M\n");
    // a base class registers for the instance (self is the derived instance)
    writeScript("BaseRegisters", "local M = {}\n"
                                 "function M:init() RegisterEngineEvent(self, 'onUpdate') end\n"
                                 "function M:onUpdate() end\n"
                                 "return M\n");
    writeScript("Derived", "local Base = require('BaseRegisters')\n"
                           "local M = setmetatable({}, {__index = Base})\n"
                           "function M:onUpdate() end\n"
                           "return M\n");
    writeScript("AfterWait", "local M = {}\n"
                             "function M:start() Coroutine.waitFrames(2); RegisterEngineEvent(self, 'onPostUpdate') end\n"
                             "function M:onPostUpdate() end\n"
                             "return M\n");
    // an attached script whose onBack a Back manager calls by hand, one that registers it, and a
    // plain module table (no script) with one
    writeScript("BackHelper", "local H = {}\n"
                              "function H.onBack() end\n"
                              "return H\n");
    writeScript("BackByHand", "local M = {}\n"
                              "function M:init() self.helper = require('BackHelper') end\n"
                              "function M:onBack() end\n"
                              "return M\n");
    writeScript("BackRegistered", "local M = {}\n"
                                  "function M:init() RegisterEngineEvent(self, 'onBack') end\n"
                                  "function M:onBack() end\n"
                                  "return M\n");
    Scene* scene = newScene();
    addScript(scene, entity(scene, "A"), "Forgot");
    addScript(scene, entity(scene, "G"), "BackByHand");
    addScript(scene, entity(scene, "H"), "BackRegistered");
    addScript(scene, entity(scene, "B"), "Forgot");
    addScript(scene, entity(scene, "C"), "InInit");
    addScript(scene, entity(scene, "D"), "InStart");
    addScript(scene, entity(scene, "E"), "AfterWait");
    addScript(scene, entity(scene, "F"), "Derived");
    std::vector<LogEntry> lines;
    struct Watch {
        LogListenerId id;
        ~Watch() { Log::removeListener(id); }
    } watch{Log::addListener([&lines](const LogEntry& entry) { lines.push_back(entry); })};
    LuaBinding::initializeLuaScripts(scene);
    auto count = [&lines](const std::string& part, uint32_t levels = LOG_LEVELS_ALL) {
        return std::count_if(lines.begin(), lines.end(), [&](const LogEntry& entry) {
            return (levels & logLevelBit(entry.level)) && entry.message.find(part) != std::string::npos;
        });
    };
    frame();
    EXPECT_EQ(count("but never registers it"), 0) << "not in the frame its start ran: a registration may still come";
    for (int i = 0; i < 6; i++) frame();
    EXPECT_EQ(count("Script 'Forgot.lua' defines onUpdate, the name of the Engine event Engine.onUpdate, but never registers "
                    "it: the engine never calls it. Register it in init with RegisterEngineEvent(self, \"onUpdate\"), or "
                    "rename it if it is a method of its own", logLevelBit(LogLevel::Info)), 1)
        << "once for the class: not per instance, not per frame";
    EXPECT_EQ(count("defines onBack"), 0) << "onBack by hand, registered or on a module table: never told";
    EXPECT_EQ(count("but never registers it"), 1) << "onHit, onEnable and helper are no engine events; the others registered";
    EXPECT_EQ(takeLog(), "") << "the unregistered onUpdate never ran";
}

// A canvas change between a script's init and its start (the editor's Game view takes its Play
// size in those frames) reaches its onCanvasChanged right after its start: its engine events were
// held until then (#404). One delivery, only to the scripts that missed it.
TEST_F(ScriptLifecycleTest, CanvasChangeBeforeStartReachesOnCanvasChangedAfterStart) {
    writeLogger("L1", "function M:onCanvasChanged() log[#log + 1] = 'canvas' .. tag(self) end\n"
                      "local base = M.init\n"
                      "function M:init() base(self); RegisterEngineEvent(self, 'onCanvasChanged') end\n");
    Scene* scene = newScene();
    const Entity a = entity(scene, "A");
    addScript(scene, a, "L1");
    LuaBinding::initializeLuaScripts(scene);
    EXPECT_EQ(takeLog(), "initA1 enableA1");
    Engine::systemViewChanged();
    EXPECT_EQ(takeLog(), "") << "held before its start";
    frame();
    EXPECT_EQ(takeLog(), "startA1 canvasA1 updateA1");
    frame();
    EXPECT_EQ(takeLog(), "") << "delivered once";
    Engine::systemViewChanged();
    EXPECT_EQ(takeLog(), "canvasA1") << "a started script gets it as it happens";

    // a script made after the change, with no change before its start, gets none
    const Entity b = entity(scene, "B");
    addScript(scene, b, "L1");
    LuaBinding::initializeLuaScripts(scene, {b});
    clearLog();
    frame();
    EXPECT_EQ(takeLog(), "startB1 updateB1");
}

namespace {
    class CppUpdater : public ScriptBase {
    public:
        CppUpdater(Scene* scene, Entity entity) : ScriptBase(scene, entity) { REGISTER_ENGINE_EVENT(onUpdate); }
        ~CppUpdater() override { UNREGISTER_ENGINE_EVENT(onUpdate); }
        void onEnable() override { scriptLifecycleCppLog.push_back("enable"); }
        void start() override { scriptLifecycleCppLog.push_back("start"); }
        void onUpdate() { if (!updated) { updated = true; scriptLifecycleCppLog.push_back("update"); } }
        bool updated = false;
    };
}

// the same for C++ engine events (REGISTER_ENGINE_EVENT)
TEST_F(ScriptLifecycleTest, CppEnabledMidFrameStartsBeforeItsFirstUpdate) {
    scriptLifecycleCppLog.clear();
    Scene* scene = newScene();
    const Entity x = entity(scene, "X");
    CppUpdater* updater = nullptr;
    Engine::onUpdate.add("lifecycle-test-enabler", std::function<void()>([&updater]() {
        if (updater && !updater->isEnabled()) updater->setEnabled(true);
    }));
    updater = addCppScript<CppUpdater>(scene, x, "CppUpdater", false);
    ScriptRuntime::awakeScene(scene);
    frame();
    EXPECT_EQ(scriptLifecycleJoined(scriptLifecycleCppLog), "enable");
    frame();
    EXPECT_EQ(scriptLifecycleJoined(scriptLifecycleCppLog), "enable start update");
    EXPECT_TRUE(updater->isActiveAndEnabled());
    Engine::onUpdate.remove("lifecycle-test-enabler");
    ScriptRuntime::unloadScenes({scene});
    scriptLifecycleDeleteCppScripts(scene);
}

// onDestroy (and onDisable) still find the GameObject's other scripts: they go after it
TEST_F(ScriptLifecycleTest, GetScriptFromOnDestroy) {
    writeScript("A1", "local M = {}\nfunction M:onDestroy() end\nreturn M\n");
    writeScript("B2",
        "local M = {}\n"
        "function M:onDisable() log[#log + 1] = 'disable' .. tostring(self:getScript('A1') ~= nil) end\n"
        "function M:onDestroy() log[#log + 1] = 'destroy' .. tostring(self:getScript('A1') ~= nil) .. "
        "tostring(GameObject.findObjectOfType('A1', true) ~= nil) end\n"
        "return M\n");
    Scene* scene = newScene();
    const Entity x = entity(scene, "X");
    addScript(scene, x, "A1");
    addScript(scene, x, "B2");
    setScene("testScene", scene);
    Engine::setScene(scene);
    LuaBinding::initializeLuaScripts(scene);
    lua("GameObject.destroyImmediate(GameObject(testScene, " + std::to_string(x) + "))");
    EXPECT_EQ(takeLog(), "disabletrue destroytruetrue");
    // a scene unload: the other GameObjects' scripts are still reachable in onDestroy
    const Entity y = entity(scene, "Y");
    const Entity z = entity(scene, "Z");
    addScript(scene, y, "B2");
    addScript(scene, z, "A1");
    ObjectManager::initializeScripts(scene, {y, z});
    lua("other = GameObject(testScene, " + std::to_string(z) + ")");
    writeScript("C3", "local M = {}\nfunction M:onDestroy() log[#log + 1] = 'cross' .. tostring(other:getScript('A1') ~= nil) end\nreturn M\n");
    const Entity w = entity(scene, "W");
    addScript(scene, w, "C3");
    ObjectManager::initializeScripts(scene, {w});
    clearLog();
    ScriptRuntime::unloadScenes({scene});
    EXPECT_NE(log().find("crosstrue"), std::string::npos) << log();
    lua("other = nil");
    Engine::removeAllScenes();
}

// a released script is not kept alive by the Event listeners it owned
TEST_F(ScriptLifecycleTest, EventListenersDoNotKeepReleasedScriptsAlive) {
    writeScript("V1",
        "local M = {}\n"
        "function M:init() shared:addListener(self, 'm'); RegisterEvent(self, shared, 'm'); weakRefs[self] = true end\n"
        "function M:m() end\n"
        "return M\n");
    lua("shared = Event(); weakRefs = setmetatable({}, {__mode = 'k'})");
    Scene* scene = newScene();
    addScript(scene, entity(scene, "X"), "V1");
    LuaBinding::initializeLuaScripts(scene);
    EXPECT_EQ(lua("return shared.listenerCount"), "2");
    EXPECT_EQ(lua("return next(weakRefs) ~= nil"), "true");
    LuaBinding::cleanupLuaScripts(scene);
    // Reading listenerCount drops released owners itself. Check collection before that cleanup.
    EXPECT_EQ(lua("collectgarbage(); collectgarbage(); local n = 0; for _ in pairs(weakRefs) do n = n + 1 end; return n"), "0")
        << "the released instance was collected";
    EXPECT_EQ(lua("return shared.listenerCount"), "0");
    lua("shared = nil; weakRefs = nil");
}

// a CancellableEvent whose deciding listener's script is destroyed by an earlier listener of the
// same invoke: that listener does not run and the invoke's result is the remaining listeners'
// (cancellable-prioritised-events AC9, R14)
TEST_F(ScriptLifecycleTest, CancellableEventOwnerReleased) {
    writeScript("Shield1",
        "local M = {}\n"
        "function M:init() gate:addListener(self, 'absorb', 5); RegisterEvent(self, gate, 'report', nil, Event.MONITOR) end\n"
        "function M:absorb(e) log[#log + 1] = 'absorb'; e:cancel() end\n"
        "function M:report(e) log[#log + 1] = 'report' end\n"
        "return M\n");
    lua("gate = CancellableEvent()");
    Scene* scene = newScene();
    const Entity x = entity(scene, "X");
    addScript(scene, x, "Shield1");
    setScene("testScene", scene);
    LuaBinding::initializeLuaScripts(scene);
    EXPECT_EQ(lua("return gate:invoke()"), "true");
    EXPECT_EQ(takeLog(), "absorb report");
    EXPECT_EQ(lua("return gate.cancelledBy"), "Shield1:absorb");
    lua("gate:addListener(function(e) log[#log + 1] = 'destroyer'; "
        "GameObject.destroyImmediate(GameObject(testScene, " + std::to_string(x) + ")) end, 10)");
    EXPECT_EQ(lua("return gate:invoke()"), "false") << "the destroyed script's listener did not veto";
    EXPECT_EQ(takeLog(), "destroyer");
    EXPECT_EQ(lua("return gate.listenerCount"), "1");
    EXPECT_EQ(lua("return tostring(gate.cancelledBy)"), "nil");
    lua("gate = nil");
}

// writing the enabled flag as the Inspector's command does (then refreshEntity): callbacks that
// instantiate many GameObjects (the component arrays move) or destroy one at once are safe
TEST_F(ScriptLifecycleTest, EnabledWriteRunsCallbacksThatMoveComponents) {
    writeScript("S1",
        "local M = {}\n"
        "function M:onEnable() if self.gameObject.name == 'X' then for i = 1, 64 do GameObject.instantiate(self.gameObject) end end end\n"
        "function M:onDisable() if self.gameObject.name == 'X' then local v = GameObject.find('V'); if v then GameObject.destroyImmediate(v) end end end\n"
        "return M\n");
    Scene* scene = newScene();
    const Entity x = entity(scene, "X");
    const Entity v = entity(scene, "V");
    addScript(scene, x, "S1", false);
    Engine::setScene(scene);
    LuaBinding::initializeLuaScripts(scene);
    const size_t before = scene->getEntityList().size();
    scene->getComponent<ScriptComponent>(x).scripts[0].enabled = true;
    ScriptRuntime::refreshEntity(scene, x);
    EXPECT_GE(scene->getEntityList().size(), before + 64);
    // read again after the callbacks (the arrays moved)
    scene->getComponent<ScriptComponent>(x).scripts[0].enabled = false;
    ScriptRuntime::refreshEntity(scene, x);
    EXPECT_FALSE(scene->isEntityCreated(v));
    Engine::removeAllScenes();
}

// a class with an __index of its own: a function that raises for what it lacks ("strict"
// classes) and a base table (inheritance); engine lookups never raise through it
TEST_F(ScriptLifecycleTest, ClassesWithTheirOwnIndex) {
    writeScript("Z1",
        "local M = {}\n"
        "function M:init() log[#log + 1] = 'init' .. tostring(self.enabled) .. tostring(self.gameObject.name) end\n"
        "setmetatable(M, {__index = function(_, k) error('strict: no member ' .. tostring(k)) end})\n"
        "return M\n");
    writeScript("Base", "local Base = {}\nfunction Base:onEnable() log[#log + 1] = 'base enable ' .. self.__name end\nreturn Base\n");
    writeScript("Derived",
        "local Base = require('Base')\n"
        "local M = setmetatable({}, {__index = Base})\n"
        "function M:start() log[#log + 1] = 'start ' .. tostring(self:getScript('Z1') ~= nil) .. tostring(self.isActiveAndEnabled) end\n"
        "return M\n");
    Scene* scene = newScene();
    const Entity x = entity(scene, "X");
    addScript(scene, x, "Z1");
    addScript(scene, x, "Derived");
    setScene("testScene", scene);
    LuaBinding::initializeLuaScripts(scene);
    EXPECT_EQ(takeLog(), "inittrueX base enable Derived");
    frame();
    EXPECT_EQ(takeLog(), "start truetrue");
    EXPECT_EQ(lua("local s = GameObject(testScene, " + std::to_string(x) + "):getScript('Z1'); s.enabled = false; "
                  "return tostring(s.enabled) .. tostring(s.isActiveAndEnabled)"), "falsefalse");
    EXPECT_NE(luaError("local s = GameObject(testScene, " + std::to_string(x) + "):getScript('Z1'); return s.missing").find("strict"),
              std::string::npos) << "the class's own rule still applies to its fields";
    ScriptRuntime::quitAll();
    EXPECT_EQ(takeLog(), "") << "messages the strict class lacks are skipped";
}

// a class defining one of the engine's members does not run
TEST_F(ScriptLifecycleTest, ClassFieldsWithReservedNames) {
    writeScript("R1", "local M = { enabled = true }\nfunction M:init() log[#log + 1] = 'init' end\nreturn M\n");
    Scene* scene = newScene();
    const Entity x = entity(scene, "X");
    addScript(scene, x, "R1");
    LuaBinding::initializeLuaScripts(scene);
    EXPECT_EQ(takeLog(), "");
    EXPECT_TRUE(logged("its table defines 'enabled'"));
}

// method calls and missing-field reads on self cost what they cost on a plain table
TEST_F(ScriptLifecycleTest, InstanceLookupsStayTableLookups) {
    writeScript("P1",
        "local M = {}\n"
        "function M:noop() end\n"
        "local function best(f) local b = math.huge; for _ = 1, 3 do local t = os.clock(); f(); b = math.min(b, os.clock() - t) end; return b end\n"
        "function M:bench(n)\n"
        "  local plain = setmetatable({}, {__index = {noop = M.noop}})\n"
        "  local a = best(function() for i = 1, n do self:noop() end end)\n"
        "  local b = best(function() for i = 1, n do plain:noop() end end)\n"
        "  local c = best(function() for i = 1, n do local _ = self.missingField end end)\n"
        "  local d = best(function() for i = 1, n do local _ = plain.missingField end end)\n"
        "  return string.format('%.3f %.3f', a / b, c / d)\n"
        "end\n"
        "return M\n");
    Scene* scene = newScene();
    const Entity x = entity(scene, "X");
    addScript(scene, x, "P1");
    setScene("testScene", scene);
    LuaBinding::initializeLuaScripts(scene);
    const std::string ratios = lua("return GameObject(testScene, " + std::to_string(x) + "):getScript('P1'):bench(1000000)");
    double method = 0, missing = 0;
    ASSERT_EQ(std::sscanf(ratios.c_str(), "%lf %lf", &method, &missing), 2) << ratios;
    // a timing ratio: printed always, enforced where perfSlack() asks for it (the benchmark run); a
    // loaded runner swings it (macOS read 1.63 for the missing field, merge-queue run 44487933891)
    std::printf("[lookup cost vs a plain table] method call %.2fx, missing field %.2fx\n", method, missing);
    if (const double slack = jasperengine::editor::test::perfSlack(); slack > 0.0) {
        EXPECT_LT(method, 1.5 * slack) << ratios;
        EXPECT_LT(missing, 1.5 * slack) << ratios;
    }
}

// a C++ script that does not override a message is learned to the first time it is sent (its base
// method ran): no longer among the receivers, never sent again
TEST_F(ScriptLifecycleTest, CppOverridesLearnedWhenSent) {
    Scene* scene = newScene();
    const Entity p = entity(scene, "P");
    CppPartial* partial = addCppScript<CppPartial>(scene, p, "CppPartial");
    EXPECT_TRUE(ScriptMessages::receivers(scene, p) & scriptMessageBit(ScriptMessage::Init)) << "not known yet";
    ScriptRuntime::awakeScene(scene);
    const ScriptMessageMask mask = ScriptMessages::receivers(scene, p);
    EXPECT_FALSE(mask & scriptMessageBit(ScriptMessage::Init)) << "its base init ran";
    EXPECT_TRUE(mask & scriptMessageBit(ScriptMessage::Enable)) << "an override";
    EXPECT_TRUE(partial->inheritedMessages & scriptMessageBit(ScriptMessage::Init));
    EXPECT_EQ(ScriptMessages::send(scene, p, ScriptMessage::ApplicationPause, nullptr,
                                   [](ScriptBase& script) { script.onApplicationPause(true); }), 1);
    EXPECT_EQ(ScriptMessages::send(scene, p, ScriptMessage::ApplicationQuit, nullptr,
                                   [](ScriptBase& script) { script.onApplicationQuit(); }), 0) << "not overridden: not counted";
    EXPECT_FALSE(ScriptMessages::receivers(scene, p) & scriptMessageBit(ScriptMessage::ApplicationQuit));
    ScriptRuntime::unloadScenes({scene});
    scriptLifecycleDeleteCppScripts(scene);
}

// S95 AC-7 (ledger S27, "a later instance read a stale class-table field"): fields a script sets
// on its table at the top level are per instance, for two instances of the file and for one
// GameObject.instantiate makes later, even after another instance changed its own
// per instance in the default mode (Shared Script Modules off); SharedScriptModules* below pin the other
TEST_F(ScriptLifecycleTest, TopLevelClassFieldsPerInstance) {
    writeScript("Limits",
        "local M = {}\n"
        "M.LIMIT = 5\n"
        "M.cache = {}\n"
        "function M:init()\n"
        "    log[#log + 1] = self.gameObject.name .. ':' .. tostring(M.LIMIT) .. ',' .. tostring(self.LIMIT) .. ','\n"
        "        .. tostring(next(self.cache) == nil) .. ',' .. tostring(rawequal(self.cache, M.cache))\n"
        "    M.LIMIT = M.LIMIT + 1\n"
        "    self.cache[self.gameObject.name] = true\n"
        "end\n"
        "function M:start()\n"
        "    if self.gameObject.name == 'A' then GameObject.instantiate(self) end\n"
        "end\n"
        "return M\n");
    Scene* scene = newScene();
    const Entity a = entity(scene, "A");
    const Entity b = entity(scene, "B");
    addScript(scene, a, "Limits");
    addScript(scene, b, "Limits");
    setScene("testScene", scene);
    LuaBinding::initializeLuaScripts(scene);
    EXPECT_EQ(takeLog(), "A:5,5,true,true B:5,5,true,true") << "each instance runs the chunk: its own LIMIT and cache";
    frame();
    EXPECT_EQ(takeLog(), "A(Clone):5,5,true,true") << "a copy made after A changed its fields starts from the file's values";
    EXPECT_EQ(lua("return GameObject(testScene, " + std::to_string(a) + "):getScript('Limits').LIMIT"), "6");
}

namespace {
    // Shared Script Modules (#565) on for one test, off again whatever happens
    struct SharedScriptModulesOn {
        SharedScriptModulesOn() { LuaBinding::setSharedScriptModules(true); }
        ~SharedScriptModulesOn() { LuaBinding::setSharedScriptModules(false); }
        SharedScriptModulesOn(const SharedScriptModulesOn&) = delete;
        SharedScriptModulesOn& operator=(const SharedScriptModulesOn&) = delete;
    };

    // a file in a subfolder: storeRuns counts its runs, `count` is a file-level local, LIMIT and
    // cache are fields of the class table
    const char* const SHARED_STORE =
        "storeRuns = (storeRuns or 0) + 1\n"
        "local count = 0\n"
        "local Store = { LIMIT = 5, cache = {} }\n"
        "function Store.bump() count = count + 1; return count end\n"
        "function Store.kind() return 'old' end\n"
        "function Store:init()\n"
        "    log[#log + 1] = self.gameObject.name .. ':' .. Store.bump() .. ',' .. tostring(self.LIMIT) .. ',' ..\n"
        "        tostring(rawequal(require('core.Store'), Store)) .. ',' .. tostring(rawequal(require('core/Store'), Store))\n"
        "    Store.LIMIT = Store.LIMIT + 1\n"
        "    self.cache[self.gameObject.name] = true\n"
        "    self.hp = 100\n"
        "end\n"
        "return Store\n";

    void addStoreScript(Scene* scene, Entity e, const std::string& path) {
        ScriptEntry entry;
        entry.type = ScriptType::LUA;
        entry.path = path;
        entry.className = "Store";
        entry.enabled = true;
        ScriptComponent component;
        component.scripts.push_back(entry);
        scene->addComponent<ScriptComponent>(e, component);
    }
}

TEST_F(ScriptLifecycleTest, SharedScriptModulesOffEveryInstanceAndRequireHaveTheirOwn) {
    std::filesystem::create_directories(dir / "core");
    writeScript("core/Store", SHARED_STORE);
    lua("storeRuns = nil");
    Scene* scene = newScene();
    addStoreScript(scene, entity(scene, "A"), "core/Store.lua");
    addStoreScript(scene, entity(scene, "B"), "core/Store.lua");
    LuaBinding::initializeLuaScripts(scene);
    EXPECT_EQ(takeLog(), "A:1,5,false,false B:1,5,false,false") << "each instance runs the file, require makes copies of its own";
}

TEST_F(ScriptLifecycleTest, SharedScriptModulesOneModuleForInstancesAndRequire) {
    SharedScriptModulesOn on;
    std::filesystem::create_directories(dir / "core");
    writeScript("core/Store", SHARED_STORE);
    lua("storeRuns = nil");
    Scene* scene = newScene();
    const Entity a = entity(scene, "A");
    const Entity b = entity(scene, "B");
    addStoreScript(scene, a, "core/Store.lua");
    addStoreScript(scene, b, "core/Store.lua");
    addStoreScript(scene, entity(scene, "C"), "./core/../core/Store.lua");
    setScene("testScene", scene);
    LuaBinding::initializeLuaScripts(scene);
    EXPECT_EQ(takeLog(), "A:1,5,true,true B:2,6,true,true C:3,7,true,true")
        << "one run: the file-level local and the class fields are shared; require, by either spelling, returns the class";
    EXPECT_EQ(lua("return storeRuns"), "1");
    const std::string sa = "GameObject(testScene, " + std::to_string(a) + "):getScript('Store')";
    const std::string sb = "GameObject(testScene, " + std::to_string(b) + "):getScript('Store')";
    EXPECT_EQ(lua("local m = require('core.Store'); return m.LIMIT .. ' ' .. tostring(m.cache.A and m.cache.B and m.cache.C)"), "8 true");
    EXPECT_EQ(lua("local x, y = " + sa + ", " + sb + "; x.hp = 1; return tostring(rawequal(x, y)) .. ' ' .. y.hp"), "false 100")
        << "self fields stay per instance";
    EXPECT_EQ(lua("return " + sa + ".gameObject.name .. " + sb + ".gameObject.name"), "AB");
    EXPECT_EQ(lua("local m = require('core.Store'); return tostring(rawget(m, 'gameObject')) .. ' ' .. tostring(rawget(m, 'enabled'))"),
              "nil nil") << "an instance's engine members are not in the module require() callers share";
}

TEST_F(ScriptLifecycleTest, SharedScriptModulesRequiredFirstAndResetBetweenPlays) {
    SharedScriptModulesOn on;
    std::filesystem::create_directories(dir / "core");
    writeScript("core/Store", SHARED_STORE);
    lua("storeRuns = nil");
    EXPECT_EQ(lua("Pre = require('core.Store'); Pre.LIMIT = 50; return storeRuns"), "1");
    Scene* first = newScene();
    addStoreScript(first, entity(first, "A"), "core/Store.lua");
    LuaBinding::initializeLuaScripts(first);
    EXPECT_EQ(takeLog(), "A:1,50,true,true") << "the attached script takes the module require() made";
    EXPECT_EQ(lua("return storeRuns"), "1");

    // Play stops and starts again
    LuaBinding::cleanupLuaScripts(first);
    LuaBinding::clearLoadedProjectModules();
    Scene* second = newScene();
    addStoreScript(second, entity(second, "A"), "core/Store.lua");
    LuaBinding::initializeLuaScripts(second);
    EXPECT_EQ(takeLog(), "A:1,5,true,true") << "a new run starts from the file";
    EXPECT_EQ(lua("return storeRuns .. ' ' .. tostring(rawequal(require('core.Store'), Pre))"), "2 false");
    lua("Pre = nil");
}

TEST_F(ScriptLifecycleTest, SharedScriptModulesReloadRunsTheFileOnce) {
    SharedScriptModulesOn on;
    std::filesystem::create_directories(dir / "core");
    writeScript("core/Store", SHARED_STORE);
    lua("storeRuns = nil");
    Scene* scene = newScene();
    const Entity a = entity(scene, "A");
    const Entity b = entity(scene, "B");
    addStoreScript(scene, a, "core/Store.lua");
    addStoreScript(scene, b, "core/Store.lua");
    setScene("testScene", scene);
    LuaBinding::initializeLuaScripts(scene);
    takeLog();

    std::string code = SHARED_STORE;
    code.replace(code.find("return 'old'"), std::strlen("return 'old'"), "return 'new'");
    const lua_reload::Report report = lua_reload::reloadScript(L(), "core/Store.lua", code,
        {{scene, a, &scene->getComponent<ScriptComponent>(a).scripts[0]}, {scene, b, &scene->getComponent<ScriptComponent>(b).scripts[0]}}, {});
    ASSERT_FALSE(report.keptOld) << report.error;
    EXPECT_EQ(report.instances, 2);
    EXPECT_EQ(lua("return storeRuns"), "2") << "the new code ran once for both instances";
    const std::string sa = "GameObject(testScene, " + std::to_string(a) + "):getScript('Store')";
    const std::string sb = "GameObject(testScene, " + std::to_string(b) + "):getScript('Store')";
    EXPECT_EQ(lua("local m = require('core.Store'); return m.kind() .. " + sa + ".kind() .. " + sb + ".kind() .. ' ' .. m.LIMIT .. ' ' .. "
                  "tostring(m.cache.A and m.cache.B)"), "newnewnew 7 true") << "the one table patched in place, its data kept";
}

// #1010: module identity. A plain module (never attached) is one table for the running game:
// scene scripts, a game test's chunk and eval-style code share it, and its file runs once. An
// attached file required as well is two states unless Shared Script Modules is on: said once.
namespace {
    const char* const PLAIN_MODULE =
        "sharedRuns = (sharedRuns or 0) + 1\n"
        "local Shared = {}\n"
        "function Shared.word() return 'real' end\n"
        "return Shared\n";

    // an attached script that uses the plain module
    const char* const MODULE_USER =
        "local Shared = require('core.Shared')\n"
        "local User = {}\n"
        "function User:init()\n"
        "    log[#log + 1] = self.gameObject.name .. ':' .. Shared.word() .. ':' .. tostring(rawequal(Shared, fromTest))\n"
        "end\n"
        "function User:say() return Shared.word() end\n"
        "return User\n";

    // the fork warnings the log has for `file`
    int moduleForkWarnings(const std::vector<std::string>& lines, const std::string& file) {
        ::jasperengine::Logger::flush();
        int count = 0;
        for (const std::string& line : lines) {
            if (line.find(file + " is attached to a GameObject and also loaded with require()") != std::string::npos &&
                line.find("Shared Script Modules") != std::string::npos) {
                count++;
            }
        }
        return count;
    }

    // a game test file's top level, run as run_tests runs it in the game's state
    bool loadTestChunk(lua_State* L, const std::string& code, std::string& error) {
        gametest::TestChunk chunk(L, gametest::Mode::Play, gametest::Settings(), gametest::Target(),
                                  [](const std::string&, std::string&) { return false; });
        return chunk.load(code, "module.test.lua", error);
    }
}

TEST_F(ScriptLifecycleTest, PlainModuleIsOneTableForScriptsTestsAndEval) {
    std::filesystem::create_directories(dir / "core");
    writeScript("core/Shared", PLAIN_MODULE);
    writeScript("User", MODULE_USER);
    lua("sharedRuns = nil; fromTest = nil");
    std::string error;
    ASSERT_TRUE(loadTestChunk(L(), "local S = require('core.Shared')\n"
                                   "S.word = function() return 'stub' end\n"
                                   "_G.fromTest = S\n", error)) << error;
    Scene* scene = newScene();
    const Entity a = entity(scene, "A");
    addScript(scene, a, "User");
    addScript(scene, entity(scene, "B"), "User");
    setScene("testScene", scene);
    LuaBinding::initializeLuaScripts(scene);
    EXPECT_EQ(takeLog(), "A:stub:true B:stub:true") << "the scene scripts get the table the test required and stubbed";
    EXPECT_EQ(lua("return tostring(rawequal(require('core.Shared'), fromTest)) .. ' ' .. sharedRuns"), "true 1")
        << "eval's require too; the file ran once";
    EXPECT_EQ(moduleForkWarnings(system.logLines, "core/Shared.lua"), 0) << "a plain module is not forked";

    // a hot reload patches the one table: every holder calls the new code
    const lua_reload::Report report = lua_reload::reloadModule(L(), "core.Shared", "core/Shared.lua",
        "local Shared = {}\nfunction Shared.word() return 'new' end\nreturn Shared\n");
    ASSERT_FALSE(report.keptOld) << report.error;
    EXPECT_EQ(lua("return fromTest.word() .. ' ' .. GameObject(testScene, " + std::to_string(a) + "):getScript('User'):say()"),
              "new new");
    lua("fromTest = nil");
}

TEST_F(ScriptLifecycleTest, PlainModuleStubInPackageLoadedIsWhatScriptsGet) {
    std::filesystem::create_directories(dir / "core");
    writeScript("core/Shared", PLAIN_MODULE);
    writeScript("User", MODULE_USER);
    lua("sharedRuns = nil; fromTest = nil");
    std::string error;
    ASSERT_TRUE(loadTestChunk(L(), "_G.fromTest = { word = function() return 'fake' end }\n"
                                   "package.loaded['core.Shared'] = fromTest\n", error)) << error;
    Scene* scene = newScene();
    addScript(scene, entity(scene, "A"), "User");
    LuaBinding::initializeLuaScripts(scene);
    EXPECT_EQ(takeLog(), "A:fake:true") << "the stub a test put in package.loaded is the module";
    EXPECT_EQ(lua("return tostring(sharedRuns)"), "nil") << "the file never ran";
    lua("fromTest = nil");
}

TEST_F(ScriptLifecycleTest, AttachedFileRequiredWarnsOncePerRun) {
    writeScript("Forked", "local Forked = {}\nfunction Forked:init() end\nreturn Forked\n");
    Scene* scene = newScene();
    addScript(scene, entity(scene, "A"), "Forked");
    addScript(scene, entity(scene, "B"), "Forked");
    LuaBinding::initializeLuaScripts(scene);
    EXPECT_EQ(moduleForkWarnings(system.logLines, "Forked.lua"), 0) << "attached only: no fork";
    lua("local m = require('Forked'); package.loaded.Forked = nil; m = require('Forked')");
    EXPECT_EQ(moduleForkWarnings(system.logLines, "Forked.lua"), 1) << "required while instances live: once, not per call";

    // the next run warns again; the other order (required first, then attached) too
    LuaBinding::cleanupLuaScripts(scene);
    LuaBinding::clearLoadedProjectModules();
    lua("require('Forked')");
    Scene* second = newScene();
    addScript(second, entity(second, "A"), "Forked");
    addScript(second, entity(second, "B"), "Forked");
    LuaBinding::initializeLuaScripts(second);
    EXPECT_EQ(moduleForkWarnings(system.logLines, "Forked.lua"), 2) << "an instance made from a required file: once per run, not per instance";
}

TEST_F(ScriptLifecycleTest, AttachedFileRequiredNoWarningWhenShared) {
    SharedScriptModulesOn on;
    writeScript("Forked", "local Forked = {}\nfunction Forked:init() end\nreturn Forked\n");
    Scene* scene = newScene();
    addScript(scene, entity(scene, "A"), "Forked");
    LuaBinding::initializeLuaScripts(scene);
    lua("require('Forked')");
    EXPECT_EQ(moduleForkWarnings(system.logLines, "Forked.lua"), 0) << "one module: nothing forked";
}

TEST_F(ScriptLifecycleTest, PlayStopClearsProjectModules) {
    std::filesystem::create_directories(dir / "core");
    writeScript("core/Shared", PLAIN_MODULE);
    lua("sharedRuns = nil");
    LuaBinding::beginPlaySession();
    lua("Pre = require('core.Shared')");
    LuaBinding::endPlaySession();
    EXPECT_EQ(lua("return tostring(package.loaded['core.Shared'] == nil) .. ' ' .. tostring(rawequal(require('core.Shared'), Pre)) .. "
                  "' ' .. sharedRuns"), "true false 2") << "edit mode after Stop loads the file again";
    lua("Pre = nil");
}

}  // namespace ScriptLifecycleTest_cpp
