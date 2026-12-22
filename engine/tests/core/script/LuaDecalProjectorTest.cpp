// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

// The Decal Projector in Lua (docs/specs/decal-projector.md AC5): DecalProjector(scene, entity) adds
// it and the Mesh it draws, its properties read and write the component, a bad size or angle
// changes nothing, and rebuild() asks for a new build.

#include "Scene.h"
#include "component/DecalProjectorComponent.h"
#include "component/MeshComponent.h"
#include "object/GameObject.h"
#include "script/LuaBinding.h"

#include "lua.hpp"
#include "LuaBridge.h"

#include "LogCapture.h"

#include <gtest/gtest.h>

#include <string>

namespace LuaDecalProjectorTest_cpp {

using namespace jasperengine;
using namespace jasperengine::test;

namespace {

    std::string runDecalLua(lua_State* L, const std::string& code){
        if (luaL_loadstring(L, code.c_str()) != LUA_OK || lua_pcall(L, 0, 0, 0) != LUA_OK){
            std::string error = lua_tostring(L, -1) ? lua_tostring(L, -1) : "(error)";
            lua_pop(L, 1);
            return error;
        }
        return std::string();
    }

}

TEST(LuaDecalProjector, HandleAddsAndEditsTheComponent){
    lua_State* L = LuaBinding::getLuaState();
    ASSERT_NE(L, nullptr);
    Scene scene;
    GameObject holder(&scene);
    luabridge::setGlobal(L, &scene, "decalScene");
    luabridge::setGlobal(L, (unsigned int)holder.getEntity(), "decalEntity");
    EXPECT_EQ(runDecalLua(L,
        "local decal = DecalProjector(decalScene, decalEntity)\n"
        "assert(decal.enabled == true)\n"
        "assert(math.abs(decal.size.x - 1) < 1e-6 and math.abs(decal.size.z - 1) < 1e-6)\n"
        "assert(math.abs(decal.maxAngle - 80) < 1e-6)\n"
        "assert(decal.triangles == 0)\n"
        "decal.size = Vector3(2, 0.5, 0.25)\n"
        "decal.maxAngle = 45\n"
        "decal.surfaceOffset = 0.01\n"
        "decal.depthBias = 4\n"
        "decal.enabled = false\n"
        "decal:rebuild()\n"
        "assert(DecalProjector(decalScene, decalEntity).maxAngle == 45)\n"), "");
    const DecalProjectorComponent* projector = scene.findComponent<DecalProjectorComponent>(holder.getEntity());
    ASSERT_NE(projector, nullptr);
    EXPECT_FLOAT_EQ(projector->size.x, 2.0f);
    EXPECT_FLOAT_EQ(projector->size.y, 0.5f);
    EXPECT_FLOAT_EQ(projector->size.z, 0.25f);
    EXPECT_FLOAT_EQ(projector->maxAngle, 45.0f);
    EXPECT_FLOAT_EQ(projector->surfaceOffset, 0.01f);
    EXPECT_FLOAT_EQ(projector->depthBias, 4.0f);
    EXPECT_FALSE(projector->enabled);
    EXPECT_TRUE(projector->needRebuild);
    // the Mesh it draws with: the built-in Lit, alpha blended, casting no shadow
    const MeshComponent* mesh = scene.findComponent<MeshComponent>(holder.getEntity());
    ASSERT_NE(mesh, nullptr);
    EXPECT_EQ(mesh->submeshes[0].material.alphaMode, MaterialAlphaMode::BLEND);
    EXPECT_FALSE(mesh->castShadows);
    // with its one submesh from the start, as a loaded one: its material is the mesh's before the first build
    EXPECT_EQ(mesh->numSubmeshes, 1u);
}

TEST(LuaDecalProjector, BadValuesAreRefused){
    lua_State* L = LuaBinding::getLuaState();
    ASSERT_NE(L, nullptr);
    Scene scene;
    GameObject holder(&scene);
    luabridge::setGlobal(L, &scene, "decalScene");
    luabridge::setGlobal(L, (unsigned int)holder.getEntity(), "decalEntity");
    LogCapture log;
    EXPECT_EQ(runDecalLua(L,
        "local decal = DecalProjector(decalScene, decalEntity)\n"
        "decal.size = Vector3(1, 0, 1)\n"
        "decal.maxAngle = 120\n"
        "decal.surfaceOffset = -1\n"), "");
    EXPECT_EQ(log.count(D_LOG_ERROR, "Decal Projector size"), 1u);
    EXPECT_EQ(log.count(D_LOG_ERROR, "Decal Projector max angle"), 1u);
    EXPECT_EQ(log.count(D_LOG_ERROR, "Decal Projector surface offset"), 1u);
    const DecalProjectorComponent& projector = scene.getComponent<DecalProjectorComponent>(holder.getEntity());
    EXPECT_FLOAT_EQ(projector.size.y, 1.0f);
    EXPECT_FLOAT_EQ(projector.maxAngle, 80.0f);
    EXPECT_FLOAT_EQ(projector.surfaceOffset, 0.002f);
}

}  // namespace LuaDecalProjectorTest_cpp
