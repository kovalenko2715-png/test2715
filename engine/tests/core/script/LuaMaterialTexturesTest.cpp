// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

// Material textures in Lua (#97; Tiling and Offset, #592): the texture fields of a Material are writable (a Texture copy),
// Material:setShaderTexture and Mesh:setShaderTexture take a Framebuffer as well as a path, and
// Mesh:setTexture(framebuffer) fills the main @texture of a library shader, as the path overload
// does, instead of the Lit's base colour the shader never reads.

#include "Scene.h"
#include "component/MeshComponent.h"
#include "object/Primitive.h"
#include "script/LuaBinding.h"
#include "texture/Framebuffer.h"

#include "lua.hpp"
#include "LuaBridge.h"

#include <gtest/gtest.h>

#include <string>

namespace LuaMaterialTexturesTest_cpp {

using namespace jasperengine;

namespace {

    std::string runMaterialLua(lua_State* L, const std::string& code){
        if (luaL_loadstring(L, code.c_str()) != LUA_OK || lua_pcall(L, 0, 0, 0) != LUA_OK){
            std::string error = lua_tostring(L, -1) ? lua_tostring(L, -1) : "(error)";
            lua_pop(L, 1);
            return error;
        }
        return std::string();
    }

    const Texture* shaderTexture(const Material& material, const std::string& name){
        for (const auto& entry : material.shaderTextures){
            if (entry.first == name)
                return &entry.second;
        }
        return nullptr;
    }

}

TEST(LuaMaterialTextures, TextureFieldsAreWritable){
    lua_State* L = LuaBinding::getLuaState();
    ASSERT_NE(L, nullptr);
    Scene scene;
    Primitive box(&scene);
    box.createBox(1.0f, 1.0f, 1.0f);
    luabridge::setGlobal(L, static_cast<Mesh*>(&box), "texturedBox");
    EXPECT_EQ(runMaterialLua(L,
        "local m = texturedBox:getMaterial(0)\n"
        "m.baseColorTexture = Texture('textures/base.png')\n"
        "m.emissiveTexture = m.baseColorTexture\n"
        "m.normalTexture = Texture('textures/normal.png')\n"
        "m.occlusionTexture = Texture('textures/ao.png')\n"
        "m.metallicRoughnessTexture = Texture('textures/mr.png')\n"
        "m.clearcoatTexture = Texture('textures/coat.png')\n"
        "texturedBox:setMaterial(0, m)\n"), "");
    const Material& material = scene.getComponent<MeshComponent>(box.getEntity()).submeshes[0].material;
    EXPECT_EQ(material.baseColorTexture.getPath(), "textures/base.png");
    EXPECT_EQ(material.emissiveTexture.getPath(), "textures/base.png");
    EXPECT_EQ(material.normalTexture.getPath(), "textures/normal.png");
    EXPECT_EQ(material.occlusionTexture.getPath(), "textures/ao.png");
    EXPECT_EQ(material.metallicRoughnessTexture.getPath(), "textures/mr.png");
    EXPECT_EQ(material.pbr.get().clearcoat.map.getPath(), "textures/coat.png");
}

TEST(LuaMaterialTextures, ShaderTextureTakesAFramebuffer){
    lua_State* L = LuaBinding::getLuaState();
    ASSERT_NE(L, nullptr);
    // (outlives the scene whose materials hold it)
    Framebuffer framebuffer;
    Scene scene;
    Primitive box(&scene);
    box.createBox(1.0f, 1.0f, 1.0f);
    scene.getComponent<MeshComponent>(box.getEntity()).submeshes[0].material.shader = "library:unlit";
    luabridge::setGlobal(L, static_cast<Mesh*>(&box), "texturedBox");
    luabridge::setGlobal(L, &framebuffer, "texturedTarget");
    EXPECT_EQ(runMaterialLua(L,
        "local m = texturedBox:getMaterial(0)\n"
        "m:setShaderTexture('u_baseTexture', texturedTarget)\n"
        "m:setShaderTexture('u_extraTexture', Texture('textures/extra.png'))\n"
        "texturedBox:setMaterial(0, m)\n"), "");
    const Material* material = &scene.getComponent<MeshComponent>(box.getEntity()).submeshes[0].material;
    const Texture* base = shaderTexture(*material, "u_baseTexture");
    ASSERT_NE(base, nullptr);
    EXPECT_EQ(base->getFramebuffer(), &framebuffer);
    const Texture* extra = shaderTexture(*material, "u_extraTexture");
    ASSERT_NE(extra, nullptr);
    EXPECT_EQ(extra->getPath(), "textures/extra.png");

    // the Mesh's own call, and nil takes it out
    EXPECT_EQ(runMaterialLua(L, "texturedBox:setShaderTexture('u_extraTexture', texturedTarget)\n"), "");
    material = &scene.getComponent<MeshComponent>(box.getEntity()).submeshes[0].material;
    extra = shaderTexture(*material, "u_extraTexture");
    ASSERT_NE(extra, nullptr);
    EXPECT_EQ(extra->getFramebuffer(), &framebuffer);
    EXPECT_EQ(runMaterialLua(L, "texturedBox:setShaderTexture('u_extraTexture', '')\n"), "");
    EXPECT_EQ(shaderTexture(scene.getComponent<MeshComponent>(box.getEntity()).submeshes[0].material, "u_extraTexture"), nullptr);
}

TEST(LuaMaterialTextures, SetTextureFramebufferFillsTheLibraryShadersMainTexture){
    lua_State* L = LuaBinding::getLuaState();
    ASSERT_NE(L, nullptr);
    // (outlives the scene whose materials hold it)
    Framebuffer framebuffer;
    Scene scene;
    Primitive box(&scene);
    box.createBox(1.0f, 1.0f, 1.0f);
    scene.getComponent<MeshComponent>(box.getEntity()).submeshes[0].material.shader = "library:unlit";
    luabridge::setGlobal(L, static_cast<Mesh*>(&box), "texturedBox");
    luabridge::setGlobal(L, &framebuffer, "texturedTarget");
    EXPECT_EQ(runMaterialLua(L, "texturedBox:setTexture(texturedTarget)\n"), "");
    const Material& material = scene.getComponent<MeshComponent>(box.getEntity()).submeshes[0].material;
    const Texture* base = shaderTexture(material, "u_baseTexture");
    ASSERT_NE(base, nullptr) << "library:unlit samples u_baseTexture, not the base colour";
    EXPECT_EQ(base->getFramebuffer(), &framebuffer);
    EXPECT_EQ(material.baseColorTexture.getFramebuffer(), nullptr);

    // the built-in Lit keeps taking it as its base colour
    Primitive lit(&scene);
    lit.createBox(1.0f, 1.0f, 1.0f);
    luabridge::setGlobal(L, static_cast<Mesh*>(&lit), "litBox");
    EXPECT_EQ(runMaterialLua(L, "litBox:setTexture(texturedTarget)\n"), "");
    EXPECT_EQ(scene.getComponent<MeshComponent>(lit.getEntity()).submeshes[0].material.baseColorTexture.getFramebuffer(), &framebuffer);
}

// #592: Tiling and Offset from Lua, on the copy then set
TEST(LuaMaterialTextures, TilingAndOffset){
    lua_State* L = LuaBinding::getLuaState();
    ASSERT_NE(L, nullptr);
    Scene scene;
    Primitive box(&scene);
    box.createBox(1.0f, 1.0f, 1.0f);
    luabridge::setGlobal(L, static_cast<Mesh*>(&box), "texturedBox");
    EXPECT_EQ(runMaterialLua(L,
        "local m = texturedBox:getMaterial(0)\n"
        "assert(m.uvScale.x == 1 and m.uvOffset.y == 0)\n"
        "m.uvScale = Vector2(3, 2)\n"
        "m.uvOffset = Vector2(0.5, 0.25)\n"
        "texturedBox:setMaterial(0, m)\n"
        "assert(texturedBox:getMaterial(0).uvScale.y == 2)\n"), "");
    const Material& material = scene.getComponent<MeshComponent>(box.getEntity()).submeshes[0].material;
    EXPECT_EQ(material.uvTransform->scale, Vector2(3.0f, 2.0f));
    EXPECT_EQ(material.uvTransform->offset, Vector2(0.5f, 0.25f));
    // back at the defaults: nothing kept
    EXPECT_EQ(runMaterialLua(L,
        "local m = texturedBox:getMaterial(0)\n"
        "m.uvScale = Vector2(1, 1)\n"
        "m.uvOffset = Vector2(0, 0)\n"
        "texturedBox:setMaterial(0, m)\n"), "");
    EXPECT_FALSE(scene.getComponent<MeshComponent>(box.getEntity()).submeshes[0].material.uvTransform.isSet());
}

}  // namespace LuaMaterialTexturesTest_cpp
