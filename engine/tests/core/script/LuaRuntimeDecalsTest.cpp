// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

// Runtime decals in Lua (docs/specs/scene-rendering-controls.md AC20, R32, R39, R40): Decals.spawn
// with a number or Vector3 size and an options table returns an integer handle, nil where nothing
// receives it; count, isAlive, remove, clear and max; a malformed argument raises an error naming it.

#include "Scene.h"
#include "System.h"
#include "component/MeshComponent.h"
#include "component/Transform.h"
#include "render/RuntimeDecals.h"
#include "script/LuaBinding.h"
#include "subsystem/MeshSystem.h"
#include "subsystem/RenderSystem.h"

#include "lua.hpp"
#include "LuaBridge.h"

#include "LogCapture.h"

#include <gtest/gtest.h>

#include <string>

namespace LuaRuntimeDecalsTest_cpp {

using namespace jasperengine;
using namespace jasperengine::test;

namespace {

    std::string runDecalsLua(lua_State* L, const std::string& code){
        if (luaL_loadstring(L, code.c_str()) != LUA_OK || lua_pcall(L, 0, 0, 0) != LUA_OK){
            std::string error = lua_tostring(L, -1) ? lua_tostring(L, -1) : "(error)";
            lua_pop(L, 1);
            return error;
        }
        return std::string();
    }

    // a wall whose front face is at z = -4.9, its transform resolved
    void addDecalsWall(Scene& scene){
        const Entity entity = scene.createEntity();
        scene.addComponent<Transform>(entity);
        Transform& transform = scene.getComponent<Transform>(entity);
        transform.position = Vector3(0.0f, 0.0f, -5.0f);
        transform.needUpdate = true;
        scene.addComponent<MeshComponent>(entity);
        MeshSystem* meshes = scene.getSystem<MeshSystem>().get();
        meshes->createBox(scene.getComponent<MeshComponent>(entity), 10.0f, 10.0f, 0.2f);
        meshes->calculateMeshAABB(scene.getComponent<MeshComponent>(entity));
        scene.getSystem<RenderSystem>()->updateTransform(transform, entity);
    }

}

TEST(LuaRuntimeDecals, SpawnCountRemoveClear){
    lua_State* L = LuaBinding::getLuaState();
    ASSERT_NE(L, nullptr);
    Scene scene;
    addDecalsWall(scene);
    luabridge::setGlobal(L, &scene, "decalsScene");
    LogCapture log;
    EXPECT_EQ(runDecalsLua(L,
        "local opts = {scene = decalsScene, lifetime = 20, fade = 2, rotation = 15}\n"
        "local a = Decals.spawn('decals/hole.png', Vector3(0, 0, -4.9), Vector3(0, 0, 1), 0.5, opts)\n"
        "assert(math.type(a) == 'integer' and a > 0, 'a handle')\n"
        "local b = Decals.spawn('decals/hole.png', Vector3(2, 0, -4.9), Vector3(0, 0, 1), Vector3(0.5, 0.25, 0.4),\n"
        "                       {scene = decalsScene, permanent = true})\n"
        "assert(b and b ~= a)\n"
        "assert(Decals.count(decalsScene) == 2)\n"
        "assert(Decals.isAlive(a) and Decals.isAlive(b))\n"
        "assert(Decals.max() == 256)\n"
        "assert(Decals.remove(a) == true)\n"
        "assert(Decals.remove(a) == false, 'a removed handle')\n"
        "assert(not Decals.isAlive(a))\n"
        "assert(Decals.count(decalsScene) == 1)\n"
        "Decals.clear(decalsScene)\n"
        "assert(Decals.count(decalsScene) == 0)\n"
        "assert(not Decals.isAlive(b))\n"
        "-- nothing in the box: nil, the reason in the log\n"
        "assert(Decals.spawn('decals/hole.png', Vector3(50, 50, 50), Vector3(0, 1, 0), 1, {scene = decalsScene}) == nil)\n"), "");
    EXPECT_GE(log.count(D_LOG_WARN, "nothing in its box"), 1u);
    EXPECT_EQ(RuntimeDecals::count(&scene), 0u);
}

TEST(LuaRuntimeDecals, MalformedArgumentsRaise){
    lua_State* L = LuaBinding::getLuaState();
    ASSERT_NE(L, nullptr);
    Scene scene;
    luabridge::setGlobal(L, &scene, "decalsScene");
    EXPECT_NE(runDecalsLua(L, "Decals.spawn(1, Vector3(), Vector3(0, 1, 0), 1)").find("material"), std::string::npos);
    EXPECT_NE(runDecalsLua(L, "Decals.spawn('a.png', 1, Vector3(0, 1, 0), 1)").find("Vector3"), std::string::npos);
    EXPECT_NE(runDecalsLua(L, "Decals.spawn('a.png', Vector3(), Vector3(0, 1, 0), 'big')").find("size"), std::string::npos);
    EXPECT_NE(runDecalsLua(L, "Decals.spawn('a.png', Vector3(), Vector3(0, 1, 0), 1, {lifetime = 'long', scene = decalsScene})")
                  .find("options.lifetime"), std::string::npos);
    EXPECT_NE(runDecalsLua(L, "Decals.spawn('a.png', Vector3(), Vector3(0, 1, 0), 1, {scene = 3})").find("scene"), std::string::npos);
    EXPECT_NE(runDecalsLua(L, "Decals.count(3)").find("scene"), std::string::npos);
    EXPECT_EQ(RuntimeDecals::count(&scene), 0u);
}

}  // namespace LuaRuntimeDecalsTest_cpp
