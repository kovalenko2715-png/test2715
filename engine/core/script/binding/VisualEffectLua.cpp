// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// Lua's VisualEffect (docs/specs/VFX-visual-effects.md R26-R35, R100): the Visual Effect
// component's handle, GameObject:getVisualEffect(), VisualEffect.spawn and its handle,
// VisualEffect.reduceFlashing and VisualEffectLoop. Bound in core: without the `vfx` module the
// calls log once and do nothing (VisualEffect.cpp), so a script naming them still runs. spawn is
// a plain lua_CFunction that frees every C++ value before lua_error (Lua is built as C: longjmp).

#include "LuaBinding.h"

#include "lua.hpp"

#include "LuaBridge.h"
#include "LuaBridgeAddon.h"

#include "Log.h"
#include "Scene.h"
#include "math/Curve.h"
#include "math/Quaternion.h"
#include "math/Vector3.h"
#include "math/Vector4.h"
#include "object/GameObject.h"
#include "object/VisualEffect.h"

#include <optional>
#include <string>

using namespace jasperengine;

namespace luabridge
{
    template<> struct Stack<VisualEffectLoop> : EnumWrapper<VisualEffectLoop>{};
}

namespace {

    // a Vector3 field of the options table at `index`; false with `error` when it is not one
    bool vfxVector3Field(lua_State* L, int index, const char* name, Vector3& out, bool& present, std::string& error){
        lua_getfield(L, index, name);
        present = !lua_isnil(L, -1);
        bool ok = true;
        if (present){
            if (auto value = luabridge::get<Vector3>(L, -1)) out = value.value();
            else ok = false;
        }
        lua_pop(L, 1);
        if (!ok) error = std::string("VisualEffect.spawn: options.") + name + " must be a Vector3.";
        return ok;
    }

    // overrides = {power = 1.5, tint = Vector4(...), ramp = Gradient(...)}
    bool vfxReadOverrides(lua_State* L, int table, std::vector<VisualEffectOverride>& out, std::string& error){
        lua_pushnil(L);
        while (lua_next(L, table) != 0){
            if (lua_type(L, -2) != LUA_TSTRING){
                lua_pop(L, 2);
                error = "VisualEffect.spawn: options.overrides is keyed by the exposed parameter's name.";
                return false;
            }
            VisualEffectOverride entry;
            entry.name = lua_tostring(L, -2);
            bool ok = true;
            if (lua_type(L, -1) == LUA_TNUMBER){
                entry.type = "float";
                entry.value = (float)lua_tonumber(L, -1);
            }else if (auto color = luabridge::get<Vector4>(L, -1)){
                entry.type = "color";
                entry.color = color.value();
            }else if (auto rgb = luabridge::get<Vector3>(L, -1)){
                entry.type = "color";
                entry.color = Vector4(rgb.value().x, rgb.value().y, rgb.value().z, 1.0f);
            }else if (auto gradient = luabridge::get<Gradient>(L, -1)){
                entry.type = "gradient";
                entry.gradient = gradient.value();
            }else{
                ok = false;
            }
            lua_pop(L, 1);
            if (!ok){
                lua_pop(L, 1);
                error = "VisualEffect.spawn: options.overrides." + entry.name + " takes a number, a Vector4 or Vector3 colour, or a Gradient.";
                return false;
            }
            out.push_back(std::move(entry));
        }
        return true;
    }

    bool vfxReadSpawn(lua_State* L, VisualEffectSpawn& spawn, std::string& error){
        if (lua_type(L, 1) != LUA_TSTRING){
            error = "VisualEffect.spawn(asset, options): asset is a .vfx path, such as \"Effects/blast.vfx\".";
            return false;
        }
        spawn.asset = lua_tostring(L, 1);
        if (lua_isnoneornil(L, 2)) return true;
        if (!lua_istable(L, 2)){
            error = "VisualEffect.spawn(asset, options): options is a table (position, rotation, scale, parent, from, to, seed, overrides).";
            return false;
        }
        bool present = false;
        if (!vfxVector3Field(L, 2, "position", spawn.position, present, error)) return false;
        bool hasFrom = false;
        bool hasTo = false;
        if (!vfxVector3Field(L, 2, "from", spawn.from, hasFrom, error)) return false;
        if (!vfxVector3Field(L, 2, "to", spawn.to, hasTo, error)) return false;
        if (hasFrom != hasTo){
            error = "VisualEffect.spawn: options.from and options.to go together (the path's two ends).";
            return false;
        }
        spawn.hasEndpoints = hasFrom && hasTo;

        bool ok = true;
        lua_getfield(L, 2, "rotation");
        if (!lua_isnil(L, -1)){
            if (auto rotation = luabridge::get<Quaternion>(L, -1)) spawn.rotation = rotation.value();
            else ok = false;
        }
        lua_pop(L, 1);
        if (!ok){
            error = "VisualEffect.spawn: options.rotation must be a Quaternion.";
            return false;
        }
        lua_getfield(L, 2, "scale");
        if (lua_type(L, -1) == LUA_TNUMBER){
            const float s = (float)lua_tonumber(L, -1);
            spawn.scale = Vector3(s, s, s);
        }else if (!lua_isnil(L, -1)){
            if (auto scale = luabridge::get<Vector3>(L, -1)) spawn.scale = scale.value();
            else ok = false;
        }
        lua_pop(L, 1);
        if (!ok){
            error = "VisualEffect.spawn: options.scale must be a number or a Vector3.";
            return false;
        }
        lua_getfield(L, 2, "path");
        if (lua_type(L, -1) == LUA_TSTRING) spawn.path = lua_tostring(L, -1);
        lua_pop(L, 1);
        lua_getfield(L, 2, "seed");
        if (lua_isinteger(L, -1)) spawn.seed = (uint32_t)lua_tointeger(L, -1);
        lua_pop(L, 1);
        lua_getfield(L, 2, "exemptFromHitStop");
        spawn.exemptFromHitStop = lua_toboolean(L, -1) != 0;
        lua_pop(L, 1);
        lua_getfield(L, 2, "scene");
        if (!lua_isnil(L, -1)){
            auto scene = luabridge::get<Scene*>(L, -1);
            if (scene && scene.value()) spawn.scene = scene.value();
            else ok = false;
        }
        lua_pop(L, 1);
        if (!ok){
            error = "VisualEffect.spawn: options.scene must be a Scene.";
            return false;
        }
        // R31: it follows its parent, in the parent's scene
        lua_getfield(L, 2, "parent");
        if (!lua_isnil(L, -1)){
            EntityHandle* parent = nullptr;
            if (luabridge::isInstance<EntityHandle>(L, -1)){
                if (auto handle = luabridge::get<EntityHandle*>(L, -1)) parent = handle.value();
            }
            if (parent && parent->getScene()){
                spawn.parent = parent->getEntity();
                spawn.scene = parent->getScene();
            }else{
                ok = false;
            }
        }
        lua_pop(L, 1);
        if (!ok){
            error = "VisualEffect.spawn: options.parent must be a GameObject of a running scene.";
            return false;
        }
        lua_getfield(L, 2, "overrides");
        if (lua_istable(L, -1)){
            ok = vfxReadOverrides(L, lua_gettop(L), spawn.overrides, error);
        }else if (!lua_isnil(L, -1)){
            ok = false;
            error = "VisualEffect.spawn: options.overrides is a table {name = value}.";
        }
        lua_pop(L, 1);
        return ok;
    }

    // VisualEffect.spawn(asset [, options]) -> VisualEffectHandle (nil when it cannot play)
    int luaVisualEffectSpawn(lua_State* L){
        bool ok = true;
        {
            VisualEffectSpawn spawn;
            std::string error;
            ok = vfxReadSpawn(L, spawn, error);
            if (ok){
                const VisualEffectHandle handle = VisualEffect::spawn(spawn);
                if (!luabridge::push(L, handle)) lua_pushnil(L);
            }else{
                lua_pushlstring(L, error.data(), error.size());
            }
        }
        if (!ok) return lua_error(L);
        return 1;
    }

}

void LuaBinding::registerVisualEffectClasses(lua_State *L){
#ifndef DISABLE_LUA_BINDINGS
    luabridge::getGlobalNamespace(L)
        .beginNamespace("VisualEffectLoop")
        .addVariable("Asset", VisualEffectLoop::Asset)
        .addVariable("On", VisualEffectLoop::On)
        .addVariable("Off", VisualEffectLoop::Off)
        .endNamespace();

    luabridge::getGlobalNamespace(L)
        .beginClass<VisualEffectHandle>("VisualEffectHandle")
        .addProperty("isPlaying", &VisualEffectHandle::isPlaying)
        .addProperty("time", &VisualEffectHandle::getTime)
        .addFunction("stop", &VisualEffectHandle::stop)
        .endClass();

    luabridge::getGlobalNamespace(L)
        .deriveClass<VisualEffect, EntityHandle>("VisualEffect")
        .addConstructor <void (*) (Scene*, Entity)> ()
        .addProperty("effect", &VisualEffect::getEffect, &VisualEffect::setEffect)
        .addProperty("time", &VisualEffect::getTime, &VisualEffect::seek)
        .addProperty("duration", &VisualEffect::getDuration)
        .addProperty("speed", &VisualEffect::getSpeed, &VisualEffect::setSpeed)
        .addProperty("loop", &VisualEffect::getLoop, &VisualEffect::setLoop)
        .addProperty("isPlaying", &VisualEffect::isPlaying)
        .addFunction("play", &VisualEffect::play)
        .addFunction("pause", &VisualEffect::pause)
        .addFunction("stop", &VisualEffect::stop)
        .addFunction("seek", &VisualEffect::seek)
        .addFunction("setFloat", &VisualEffect::setFloat)
        .addFunction("setColor", &VisualEffect::setColor)
        .addFunction("setGradient", &VisualEffect::setGradient)
        // each end a Vector3 (world) or a GameObject it follows (particle-limits-paths-skinned-shape.md R7)
        .addFunction("setPathEndpoints", +[](VisualEffect* self, const std::string& path, lua_State* L) -> bool {
            Vector3 points[2];
            Entity objects[2] = {NULL_ENTITY, NULL_ENTITY};
            for (int k = 0; k < 2; k++){
                const int index = 3 + k;
                if (luabridge::isInstance<GameObject>(L, index)){
                    GameObject* object = luabridge::Stack<GameObject*>::get(L, index).value();
                    if (!object || object->getScene() != self->getScene()){
                        Log::warn("VisualEffect:setPathEndpoints: a GameObject of the same scene");
                        return false;
                    }
                    objects[k] = object->getEntity();
                }else if (luabridge::isInstance<Vector3>(L, index)){
                    points[k] = luabridge::Stack<Vector3>::get(L, index).value();
                }else{
                    Log::warn("VisualEffect:setPathEndpoints(path, from, to): each end a Vector3 or a GameObject");
                    return false;
                }
            }
            if (objects[0] == NULL_ENTITY && objects[1] == NULL_ENTITY) return self->setPathEndpoints(path, points[0], points[1]);
            return self->setPathEndpoints(path, points[0], objects[0], points[1], objects[1]);
        })
        .addFunction("setPath", &VisualEffect::setPath)
        .addFunction("clearPath", &VisualEffect::clearPath)
        .addFunction("onFinished", &VisualEffect::onFinished)
        .addFunction("onMarker", &VisualEffect::onMarker)
        .addStaticFunction("spawn", &luaVisualEffectSpawn)
        .addStaticProperty("reduceFlashing", &VisualEffect::getReduceFlashing, &VisualEffect::setReduceFlashing)
        .endClass();

    // the Visual Effect of the GameObject, nil when it has none
    luabridge::getGlobalNamespace(L)
        .beginClass<GameObject>("GameObject")
        .addFunction("getVisualEffect", +[](GameObject* self) -> std::optional<VisualEffect> {
            Scene* scene = self->getScene();
            if (!scene || !scene->isEntityCreated(self->getEntity()) || !scene->findComponent<VisualEffectComponent>(self->getEntity())){
                return std::nullopt;
            }
            return VisualEffect(scene, self->getEntity());
        })
        .endClass();
#endif //DISABLE_LUA_BINDINGS
}
