// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// A GameObject handle, or a Scene object, that outlives what it names. Kept by Lua past its scene's deletion (a module
// table across a scene load, the port's S335) its scene pointer dangles: every call was a
// use-after-free. Kept past its GameObject's destruction (WS44) each call logged an engine error
// even inside pcall. Both now raise a Lua error before the call, nothing logged; `exists`,
// `entity`, `scene` and `entityOwned` still answer (engine/libs/luabridge3/PATCHES.md, change 9).

#include "Scene.h"
#include "object/EntityHandle.h"
#include "object/GameObject.h"
#include "script/LuaBinding.h"
#include "script/ScriptRuntime.h"
#include "../ecs/EcsTestUtil.h"
#include "component/Transform.h"
#include "LogCapture.h"

#include "lua.hpp"
#include "LuaBridge.h"

#include <gtest/gtest.h>

#include <string>

namespace EntityHandleTest_cpp {

using namespace jasperengine;
using namespace jasperengine::test;

namespace {

    // runs a chunk; "" on success, else the error message
    std::string runHandleLua(const std::string& code){
        lua_State* L = LuaBinding::getLuaState();
        if (luaL_loadstring(L, code.c_str()) != LUA_OK || lua_pcall(L, 0, 0, 0) != LUA_OK){
            std::string error = lua_tostring(L, -1) ? lua_tostring(L, -1) : "(error)";
            lua_pop(L, 1);
            return error;
        }
        return std::string();
    }

    void setEntityGlobal(Entity entity){
        lua_State* L = LuaBinding::getLuaState();
        lua_pushinteger(L, static_cast<lua_Integer>(entity));
        lua_setglobal(L, "handleEntity");
    }

}

TEST(EntityHandle, CopiesWatchTheirScene){
    Scene* scene = new Scene();
    const Entity entity = makeTransformEntity(*scene);
    GameObject observer(scene, entity);
    GameObject copy(observer);
    GameObject assigned(scene, NULL_ENTITY);
    assigned = observer;
    for (const GameObject* handle : {&observer, &copy, &assigned}){
        EXPECT_EQ(handle->getScene(), scene);
        EXPECT_TRUE(static_cast<bool>(*handle));
    }

    delete scene;
    for (const GameObject* handle : {&observer, &copy, &assigned}){
        // checked first: a handle that still holds the deleted scene would read it next
        ASSERT_EQ(handle->getScene(), nullptr) << "no dangling scene pointer";
        EXPECT_FALSE(static_cast<bool>(*handle));
        EXPECT_EQ(handle->getEntity(), entity);
    }
}

TEST(EntityHandle, LuaCallOnAHandleOfADeletedSceneRaises){
    lua_State* L = LuaBinding::getLuaState();
    ASSERT_NE(L, nullptr);
    Scene* scene = new Scene();
    const Entity entity = makeTransformEntity(*scene);
    scene->setEntityName(entity, "Kept");
    luabridge::setGlobal(L, GameObject(scene, entity), "keptHandle");
    setEntityGlobal(entity);
    ASSERT_EQ(runHandleLua("assert(keptHandle.name == 'Kept')"), "");
    delete scene;
    Scene live;
    luabridge::setGlobal(L, &live, "handleScene2");
    lua_pushinteger(L, static_cast<lua_Integer>(makeTransformEntity(live)));
    lua_setglobal(L, "handleEntity2");

    LogCapture log;
    EXPECT_EQ(runHandleLua(R"(
        -- a property getter, a member function and a lambda bound as a member: refused before
        -- they touch the deleted scene
        local ok, message = pcall(function() return keptHandle.name end)
        assert(not ok and tostring(message):find("its scene was unloaded", 1, true), "name: " .. tostring(message))
        ok, message = pcall(keptHandle.setActive, keptHandle, false)
        assert(not ok and tostring(message):find("no longer exists", 1, true), "setActive: " .. tostring(message))
        ok, message = pcall(keptHandle.getWorldPosition, keptHandle)
        assert(not ok and tostring(message):find("no longer exists", 1, true), "getWorldPosition: " .. tostring(message))
        ok, message = pcall(function() keptHandle.name = "Other" end)
        assert(not ok, "a property setter")
        -- what still answers
        assert(keptHandle.exists == false, "exists")
        assert(keptHandle.scene == nil, "no scene")
        assert(keptHandle.entity == handleEntity, "entity")
        assert(keptHandle.entityOwned == false, "entityOwned")
        -- as an argument it is refused too (LuaBridge change 11 in typed decodes; GameObject.destroy's
        -- own reader takes it as no GameObject)
        ok, message = pcall(keptHandle.addChild, GameObject(handleScene2, handleEntity2), keptHandle)
        assert(not ok and tostring(message):find("its scene was unloaded", 1, true), "an argument: " .. tostring(message))
        keptHandle, handleScene2, handleEntity2 = nil, nil, nil
    )"), "");
    EXPECT_EQ(log.errors().size(), 0u) << log.describeErrors();
}

TEST(EntityHandle, LuaCallOnADestroyedGameObjectRaisesWithoutLogging){
    lua_State* L = LuaBinding::getLuaState();
    ASSERT_NE(L, nullptr);
    Scene scene;
    const Entity live = makeTransformEntity(scene);
    const Entity gone = makeTransformEntity(scene);
    scene.setEntityName(live, "Live");
    luabridge::setGlobal(L, &scene, "handleScene");
    luabridge::setGlobal(L, GameObject(&scene, live), "liveHandle");
    luabridge::setGlobal(L, GameObject(&scene, gone), "staleHandle");
    setEntityGlobal(gone);
    scene.destroyEntity(gone);

    LogCapture log;
    EXPECT_EQ(runHandleLua(R"(
        assert(liveHandle.exists and liveHandle.name == "Live", "a live handle works")
        assert(staleHandle.exists == false, "exists")
        local ok, message = pcall(function() return staleHandle.name end)
        assert(not ok and tostring(message):find("it was destroyed", 1, true), "name: " .. tostring(message))
        ok, message = pcall(staleHandle.getWorldPosition, staleHandle)
        assert(not ok and tostring(message):find("it was destroyed", 1, true), "getWorldPosition: " .. tostring(message))
        -- wrapping a stale id is a probe
        local wrapped = GameObject(handleScene, handleEntity)
        assert(wrapped.exists == false and wrapped.entity == handleEntity, "wrapped stale id")
        ok, message = pcall(wrapped.isActive, wrapped)
        assert(not ok and tostring(message):find("GameObject " .. handleEntity, 1, true), "names the id: " .. tostring(message))
        staleHandle = nil
        liveHandle = nil
        handleScene = nil
    )"), "");
    EXPECT_EQ(log.errors().size(), 0u) << log.describeErrors();
}

// A scene unloaded but not deleted (the editor keeps a Play scene a load replaced until Stop, and
// plays a scene it switched away from again in the same Scene): its handles were still valid, and
// read the unloaded scene's data (a game project on nightly-20261208)
TEST(EntityHandle, AHandleOfAnUnloadedSceneIsStaleWhileTheSceneLives){
    lua_State* L = LuaBinding::getLuaState();
    ASSERT_NE(L, nullptr);
    Scene scene;
    const Entity entity = makeTransformEntity(scene);
    scene.setEntityName(entity, "Player");
    luabridge::setGlobal(L, &scene, "handleScene");
    setEntityGlobal(entity);
    ASSERT_EQ(runHandleLua(R"(
        kept = {GameObject(handleScene, handleEntity), EntityHandle(handleScene, handleEntity),
                Outline(handleScene, handleEntity)}
        for i, handle in ipairs(kept) do assert(handle.exists, "valid before the unload " .. i) end
        assert(kept[1].name == "Player" and kept[3].enabled ~= nil)
    )"), "");
    const GameObject cppKept(&scene, entity);
    ASSERT_TRUE(cppKept.existsInLoadedScene());

    ScriptRuntime::unloadScenes({&scene});
    ASSERT_TRUE(scene.isEntityCreated(entity)) << "the Scene and its data are still there";
    EXPECT_FALSE(cppKept.existsInLoadedScene()) << "what a compiled script asks";
    EXPECT_EQ(cppKept.getLoadedScene(), nullptr);
    EXPECT_EQ(cppKept.getEntity(), entity);
    // the editor's own handles into its played scene (camera, gizmos) live on past the Play
    EXPECT_TRUE(cppKept.exists());
    EXPECT_EQ(cppKept.getScene(), &scene);

    LogCapture log;
    EXPECT_EQ(runHandleLua(R"(
        for i, handle in ipairs(kept) do
            assert(handle.exists == false, "exists " .. i)
            assert(handle.scene == nil and handle.entity == handleEntity, "probes " .. i)
            local ok, message = pcall(function() return handle.name end)
            assert(not ok and tostring(message):find("its scene was unloaded", 1, true), "name " .. i .. ": " .. tostring(message))
            ok, message = pcall(handle.isActive, handle)
            assert(not ok and tostring(message):find("its scene was unloaded", 1, true), "isActive " .. i .. ": " .. tostring(message))
            ok = pcall(function() handle.name = "Ghost" end)
            assert(not ok, "a property setter " .. i)
        end
        local ok, message = pcall(kept[1].getWorldPosition, kept[1])
        assert(not ok and tostring(message):find("its scene was unloaded", 1, true), "getWorldPosition: " .. tostring(message))
        ok, message = pcall(function() return kept[3].enabled end)
        assert(not ok and tostring(message):find("its scene was unloaded", 1, true), "Outline.enabled: " .. tostring(message))
    )"), "");
    EXPECT_EQ(scene.getEntityName(entity), "Player") << "the setters were refused";

    // the same Scene plays again with the same GameObject (same id): a new handle is valid, the
    // kept ones never come back
    const GameObject cppFresh(&scene, entity);
    EXPECT_TRUE(cppFresh.existsInLoadedScene());
    EXPECT_FALSE(cppKept.existsInLoadedScene());
    // the new Play's Scene object, as its scripts get it: the one kept from before the unload is
    // stale too (change 12) and is refused as GameObject's argument
    luabridge::setGlobal(L, &scene, "handleScene");
    EXPECT_EQ(runHandleLua(R"(
        local fresh = GameObject(handleScene, handleEntity)
        assert(fresh.exists and fresh.name == "Player", "a handle made after the unload")
        assert(fresh.entity == kept[1].entity and kept[1].exists == false, "same id, the kept handle stays stale")
    )"), "");
    ScriptRuntime::unloadScenes({&scene});
    EXPECT_FALSE(cppFresh.existsInLoadedScene()) << "and the next unload makes that one stale too";
    EXPECT_EQ(log.errors().size(), 0u) << log.describeErrors();
    EXPECT_EQ(runHandleLua("kept = nil; handleScene = nil"), "");
}

// A handle C++ holds across an unload of a Scene that plays again (the editor's Play stop, an HTML
// UI document's handle a test or the engine keeps) reaches the next Play's scripts live: a pushed
// handle is stamped when it is pushed (main 0e6e2c1fd: IntegrationTest.PlayStopCyclesLeakNothing
// refused its second cycle's document). The one a script kept from the earlier Play stays stale, and
// cannot be laundered into C++ (where a copy would be stamped live): refused as an argument and as
// a setter's value, also once the Scene plays again with another GameObject under its id
TEST(EntityHandle, AStaleHandleIsRefusedAsAnArgumentAndCannotBeLaundered){
    lua_State* L = LuaBinding::getLuaState();
    ASSERT_NE(L, nullptr);
    Scene scene;
    const Entity entity = makeTransformEntity(scene);
    const Entity holder = makeTransformEntity(scene);
    scene.setEntityName(entity, "Document");
    const GameObject held(&scene, entity);
    luabridge::setGlobal(L, held, "firstPlay");
    ASSERT_EQ(runHandleLua("assert(firstPlay.exists and firstPlay.name == 'Document')"), "");

    ScriptRuntime::unloadScenes({&scene});
    EXPECT_FALSE(held.existsInLoadedScene()) << "the C++ object itself still says what it was bound at";
    const GameObject copied = held;
    EXPECT_TRUE(copied.existsInLoadedScene()) << "a copy is stamped now";
    // the Scene plays again, another GameObject under the kept one's id
    scene.destroyEntity(entity);
    ASSERT_TRUE(scene.recreateEntity(entity));
    scene.addComponent<Transform>(entity, Transform());
    scene.setEntityName(entity, "Other");
    luabridge::setGlobal(L, held, "secondPlay");
    luabridge::setGlobal(L, GameObject(&scene, holder), "holder");
    LogCapture log;
    EXPECT_EQ(runHandleLua(R"(
        assert(secondPlay.exists and secondPlay.name == "Other", "pushed after the unload: live")
        assert(firstPlay.exists == false, "kept by the script across it: stale")
        local ok, message = pcall(function() return firstPlay.name end)
        assert(not ok and tostring(message):find("its scene was unloaded", 1, true), tostring(message))
        -- no way into C++: a typed argument, an overloaded one, a property's value
        ok, message = pcall(holder.addChild, holder, firstPlay)
        assert(not ok and tostring(message):find("its scene was unloaded", 1, true), "addChild: " .. tostring(message))
        holder.parent = nil
        holder:setParent(firstPlay)
        assert(holder.parent == nil, "setParent took no GameObject from it")
        secondPlay.parent = firstPlay
        assert(secondPlay.parent == nil, "the parent setter took no GameObject from it")
        assert(firstPlay.exists == false and firstPlay.entity == secondPlay.entity, "the same id, still stale")
        firstPlay, secondPlay, holder = nil, nil, nil
    )"), "");
    EXPECT_EQ(scene.getEntityName(entity), "Other");
    EXPECT_TRUE(log.errors().size() >= 2u) << "setParent and the parent setter said they took no GameObject";
}

// A Scene object Lua keeps (a module's `self.scene`, a closure's local) past its scene's unload
// answered for the unloaded scene, the editor's case (its Play keeps a replaced scene alive):
// stale once unloaded, as a handle is (engine/libs/luabridge3/PATCHES.md, change 12)
TEST(EntityHandle, ASceneKeptByAScriptIsStaleOnceUnloaded){
    lua_State* L = LuaBinding::getLuaState();
    ASSERT_NE(L, nullptr);
    Scene scene;
    const Entity entity = makeTransformEntity(scene);
    scene.setEntityName(entity, "Player");
    luabridge::setGlobal(L, &scene, "keptScene");
    setEntityGlobal(entity);
    // (exists last: without change 12 there is no Scene.exists, and the stale calls below are the red)
    EXPECT_EQ(runHandleLua(R"(
        assert(keptScene:getEntityName(handleEntity) == "Player" and GameObject(keptScene, handleEntity).exists)
        sceneKeys = {[keptScene] = true}
        assert(keptScene.exists == true, "exists before the unload")
    )"), "");

    ScriptRuntime::unloadScenes({&scene});
    ASSERT_TRUE(scene.isEntityCreated(entity)) << "the Scene and its data are still there";
    LogCapture log;
    EXPECT_EQ(runHandleLua(R"(
        local ok, message = pcall(keptScene.getEntityName, keptScene, handleEntity)
        assert(not ok and tostring(message):find("Scene no longer exists: it was unloaded", 1, true), "an EntityRegistry member: " .. tostring(message))
        ok, message = pcall(function() return keptScene:findEntity("Player") end)
        assert(not ok and tostring(message):find("it was unloaded", 1, true), "findEntity: " .. tostring(message))
        ok, message = pcall(function() return keptScene.sceneTime end)
        assert(not ok and tostring(message):find("it was unloaded", 1, true), "a property: " .. tostring(message))
        ok, message = pcall(GameObject, keptScene, handleEntity)
        assert(not ok and tostring(message):find("a Scene that was unloaded", 1, true), "an argument: " .. tostring(message))
        assert(keptScene.exists == false, "exists")
        -- kept, compared, a table key, printed: nothing raises
        assert(keptScene == keptScene and sceneKeys[keptScene] and tostring(keptScene):find("Scene", 1, true))
    )"), "");
    // a push after the unload (the same Scene playing again) is live
    luabridge::setGlobal(L, &scene, "freshScene");
    EXPECT_EQ(runHandleLua(R"(
        assert(freshScene.exists and freshScene:getEntityName(handleEntity) == "Player", "a later push")
        assert(keptScene.exists == false, "the kept one stays stale")
        keptScene, freshScene, sceneKeys = nil, nil, nil
    )"), "");
    EXPECT_EQ(log.errors().size(), 0u) << log.describeErrors();
}

// The exported game's case: the Scene a script kept was deleted by the load; every call read freed
// memory (an ASan run reports a heap-use-after-free on main). Refused from what the push stored
TEST(EntityHandle, ASceneKeptByAScriptAfterItsDeletionIsRefusedWithoutReadingIt){
    lua_State* L = LuaBinding::getLuaState();
    ASSERT_NE(L, nullptr);
    Scene* scene = new Scene();
    const Entity entity = makeTransformEntity(*scene);
    scene->setEntityName(entity, "Player");
    luabridge::setGlobal(L, scene, "goneScene");
    setEntityGlobal(entity);
    delete scene;

    EXPECT_EQ(runHandleLua(R"(
        local ok, message = pcall(goneScene.getEntityName, goneScene, handleEntity)
        assert(not ok and tostring(message):find("Scene no longer exists: it was deleted", 1, true), "getEntityName: " .. tostring(message))
        ok, message = pcall(function() return goneScene:findEntity("Player") end)
        assert(not ok and tostring(message):find("it was deleted", 1, true), "findEntity: " .. tostring(message))
        ok, message = pcall(GameObject, goneScene, handleEntity)
        assert(not ok and tostring(message):find("a Scene that was deleted", 1, true), "an argument: " .. tostring(message))
        assert(goneScene.exists == false and tostring(goneScene) ~= nil)
        goneScene = nil
    )"), "");
}

}  // namespace EntityHandleTest_cpp
