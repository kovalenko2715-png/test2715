// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT
//
// The Decal Projector in Lua (docs/specs/decal-projector.md): the DecalProjector handle; and the
// runtime decals (docs/specs/scene-rendering-controls.md R32, R39, R40): Decals.spawn and the pool.
// The Decals functions are plain lua_CFunctions that free every C++ value before lua_error (Lua is
// built as C: longjmp).

#include "LuaBinding.h"

#include "lua.hpp"

#include "LuaBridge.h"
#include "LuaBridgeAddon.h"

#include "Engine.h"
#include "Scene.h"
#include "object/DecalProjector.h"
#include "render/RuntimeDecals.h"

#include <cstdint>
#include <string>

using namespace jasperengine;

#ifndef DISABLE_LUA_BINDINGS
namespace {

    bool luaDecalsVector3(lua_State* L, int index, Vector3& out){
        if (!luabridge::isInstance<Vector3>(L, index))
            return false;
        auto value = luabridge::get<Vector3>(L, index);
        if (!value)
            return false;
        out = value.value();
        return true;
    }

    // a Scene at index, or the main scene (Engine.scene) when nil or left out
    bool luaDecalsScene(lua_State* L, int index, const char* function, Scene*& scene, std::string& error){
        if (lua_isnoneornil(L, index)){
            scene = Engine::getScene();
            return true;
        }
        if (luabridge::isInstance<Scene*>(L, index)){
            auto value = luabridge::get<Scene*>(L, index);
            if (value && value.value()){
                scene = value.value();
                return true;
            }
        }
        error = std::string(function) + ": scene must be a Scene (or nil: Engine.scene)";
        return false;
    }

    bool luaDecalsNumberOption(lua_State* L, int table, const char* name, float& out, std::string& error){
        lua_getfield(L, table, name);
        bool ok = true;
        if (!lua_isnil(L, -1)){
            if (lua_type(L, -1) == LUA_TNUMBER){
                out = (float)lua_tonumber(L, -1);
            }else{
                error = std::string("Decals.spawn: options.") + name + " must be a number";
                ok = false;
            }
        }
        lua_pop(L, 1);
        return ok;
    }

    bool luaDecalsReadSpawn(lua_State* L, DecalSpawn& spawn, Scene*& scene, std::string& error){
        if (lua_type(L, 1) != LUA_TSTRING){
            error = "Decals.spawn(material, point, normal, size [, options]): material is a .material or texture path";
            return false;
        }
        spawn.material = lua_tostring(L, 1);
        if (!luaDecalsVector3(L, 2, spawn.point) || !luaDecalsVector3(L, 3, spawn.normal)){
            error = "Decals.spawn(material, point, normal, size [, options]): point and normal must be Vector3s";
            return false;
        }
        if (lua_type(L, 4) == LUA_TNUMBER){
            const float side = (float)lua_tonumber(L, 4);
            spawn.size = Vector3(side, side, side);
        }else if (!luaDecalsVector3(L, 4, spawn.size)){
            error = "Decals.spawn: size must be a number (a square as deep as wide) or a Vector3 (width, height, depth)";
            return false;
        }
        scene = Engine::getScene();
        if (lua_isnoneornil(L, 5))
            return true;
        if (!lua_istable(L, 5)){
            error = "Decals.spawn: options is a table (rotation, lifetime, fade, permanent, maxAngle, scene)";
            return false;
        }
        if (!luaDecalsNumberOption(L, 5, "rotation", spawn.rotation, error) || !luaDecalsNumberOption(L, 5, "lifetime", spawn.lifetime, error) ||
                !luaDecalsNumberOption(L, 5, "fade", spawn.fade, error) || !luaDecalsNumberOption(L, 5, "maxAngle", spawn.maxAngle, error))
            return false;
        lua_getfield(L, 5, "permanent");
        spawn.permanent = lua_toboolean(L, -1) != 0;
        lua_pop(L, 1);
        lua_getfield(L, 5, "scene");
        const bool sceneOk = luaDecalsScene(L, lua_gettop(L), "Decals.spawn: options.scene", scene, error);
        lua_pop(L, 1);
        return sceneOk;
    }

    // Decals.spawn(material, point, normal, size [, options]) -> integer handle, or nil (the reason logged)
    int luaDecalsSpawn(lua_State* L){
        bool ok = true;
        {
            DecalSpawn spawn;
            Scene* scene = nullptr;
            std::string error;
            ok = luaDecalsReadSpawn(L, spawn, scene, error);
            if (ok){
                const uint32_t handle = RuntimeDecals::spawn(scene, spawn);
                if (handle != 0)
                    lua_pushinteger(L, (lua_Integer)handle);
                else
                    lua_pushnil(L);
            }else{
                lua_pushlstring(L, error.data(), error.size());
            }
        }
        if (!ok) return lua_error(L);
        return 1;
    }

    uint32_t luaDecalsHandle(lua_State* L, int index){
        if (!lua_isinteger(L, index))
            return 0;
        const lua_Integer value = lua_tointeger(L, index);
        return value > 0 && value <= (lua_Integer)UINT32_MAX ? (uint32_t)value : 0u;
    }

    // Decals.remove(handle) -> boolean (false: not alive)
    int luaDecalsRemove(lua_State* L){
        lua_pushboolean(L, RuntimeDecals::remove(luaDecalsHandle(L, 1)) ? 1 : 0);
        return 1;
    }

    // Decals.isAlive(handle) -> boolean
    int luaDecalsIsAlive(lua_State* L){
        lua_pushboolean(L, RuntimeDecals::isAlive(luaDecalsHandle(L, 1)) ? 1 : 0);
        return 1;
    }

    // Decals.clear([scene])
    int luaDecalsClear(lua_State* L){
        bool ok = true;
        {
            Scene* scene = nullptr;
            std::string error;
            ok = luaDecalsScene(L, 1, "Decals.clear", scene, error);
            if (ok){
                if (scene) RuntimeDecals::clear(scene);
            }else{
                lua_pushlstring(L, error.data(), error.size());
            }
        }
        if (!ok) return lua_error(L);
        return 0;
    }

    // Decals.count([scene]) -> integer
    int luaDecalsCount(lua_State* L){
        bool ok = true;
        {
            Scene* scene = nullptr;
            std::string error;
            ok = luaDecalsScene(L, 1, "Decals.count", scene, error);
            if (ok)
                lua_pushinteger(L, scene ? (lua_Integer)RuntimeDecals::count(scene) : 0);
            else
                lua_pushlstring(L, error.data(), error.size());
        }
        if (!ok) return lua_error(L);
        return 1;
    }

    // Decals.max() -> integer: Max Decals under the Device Tier's cap
    int luaDecalsMax(lua_State* L){
        lua_pushinteger(L, (lua_Integer)RuntimeDecals::maxDecals());
        return 1;
    }

}
#endif //DISABLE_LUA_BINDINGS

void LuaBinding::registerDecalProjectorClasses(lua_State *L){
#ifndef DISABLE_LUA_BINDINGS
    luabridge::getGlobalNamespace(L)
        .deriveClass<DecalProjector, EntityHandle>("DecalProjector")
        .addConstructor <void (*) (Scene*, Entity)> ()
        .addProperty("enabled", &DecalProjector::isEnabled, &DecalProjector::setEnabled)
        .addProperty("size", &DecalProjector::getSize, &DecalProjector::setSize)
        .addProperty("maxAngle", &DecalProjector::getMaxAngle, &DecalProjector::setMaxAngle)
        .addProperty("surfaceOffset", &DecalProjector::getSurfaceOffset, &DecalProjector::setSurfaceOffset)
        .addProperty("depthBias", &DecalProjector::getDepthBias, &DecalProjector::setDepthBias)
        .addProperty("triangles", &DecalProjector::getTriangles)
        .addFunction("setTexture", &DecalProjector::setTexture)
        .addFunction("rebuild", &DecalProjector::rebuild)
        .endClass();

    luabridge::getGlobalNamespace(L)
        .beginClass<RuntimeDecals>("Decals")
        .addStaticFunction("spawn", &luaDecalsSpawn)
        .addStaticFunction("remove", &luaDecalsRemove)
        .addStaticFunction("clear", &luaDecalsClear)
        .addStaticFunction("count", &luaDecalsCount)
        .addStaticFunction("max", &luaDecalsMax)
        .addStaticFunction("isAlive", &luaDecalsIsAlive)
        .endClass();
#endif //DISABLE_LUA_BINDINGS
}
