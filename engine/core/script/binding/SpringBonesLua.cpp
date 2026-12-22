// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT
//
// Spring Bones in Lua (docs/specs/skeleton-sharing-spring-bones-variations.md R39): the handle,
// with a chain as a table of its settings by index (0-based) or name.

#include "LuaBinding.h"

#include "lua.hpp"

#include "LuaBridge.h"
#include "LuaBridgeAddon.h"

#include "component/SpringBonesComponent.h"
#include "object/SpringBones.h"

using namespace jasperengine;

#ifndef DISABLE_LUA_BINDINGS
namespace{

    // a chain argument: its index (0-based) or its name; -1 (with an error raised) when none
    int springChainArg(SpringBones* self, lua_State* L, int arg){
        int index = -1;
        if (lua_isinteger(L, arg)) index = (int)lua_tointeger(L, arg);
        else if (lua_type(L, arg) == LUA_TSTRING) index = self->findChain(lua_tostring(L, arg));
        if (index < 0 || index >= self->getChainCount()){
            luaL_error(L, "SpringBones: no chain %s (an index from 0 or a chain name)", luaL_tolstring(L, arg, nullptr));
            return -1;
        }
        return index;
    }

    float springField(lua_State* L, int table, const char* key, float value){
        lua_getfield(L, table, key);
        if (lua_isnumber(L, -1)) value = (float)lua_tonumber(L, -1);
        lua_pop(L, 1);
        return value;
    }

}
#endif //DISABLE_LUA_BINDINGS

void LuaBinding::registerSpringBonesClasses(lua_State *L){
#ifndef DISABLE_LUA_BINDINGS
    luabridge::getGlobalNamespace(L)
        .deriveClass<SpringBones, EntityHandle>("SpringBones")
        .addConstructor <void (*) (Scene*, Entity)> ()
        .addProperty("enabled", &SpringBones::isEnabled, &SpringBones::setEnabled)
        .addProperty("chainCount", &SpringBones::getChainCount)
        .addFunction("reset", &SpringBones::reset)
        .addFunction("addImpulse", &SpringBones::addImpulse)
        .addFunction("findChain", &SpringBones::findChain)
        // {name, rootBone, enabled, stiffness, damping, gravity, drag, angleLimit, radius}
        .addFunction("getChain", +[](SpringBones* self, lua_State* L) -> luabridge::LuaRef {
            const int index = springChainArg(self, L, 2);
            const SpringBoneChain chain = self->getChain(index);
            luabridge::LuaRef table = luabridge::newTable(L);
            table["name"] = chain.name;
            table["rootBone"] = chain.rootBone;
            table["enabled"] = chain.enabled;
            table["stiffness"] = chain.stiffness;
            table["damping"] = chain.damping;
            table["gravity"] = chain.gravity;
            table["drag"] = chain.drag;
            table["angleLimit"] = chain.angleLimit;
            table["radius"] = chain.radius;
            return table;
        })
        // only the fields the table gives change
        .addFunction("setChain", +[](SpringBones* self, lua_State* L) {
            const int index = springChainArg(self, L, 2);
            luaL_checktype(L, 3, LUA_TTABLE);
            SpringBoneChain chain = self->getChain(index);
            chain.stiffness = springField(L, 3, "stiffness", chain.stiffness);
            chain.damping = springField(L, 3, "damping", chain.damping);
            chain.drag = springField(L, 3, "drag", chain.drag);
            chain.angleLimit = springField(L, 3, "angleLimit", chain.angleLimit);
            chain.radius = springField(L, 3, "radius", chain.radius);
            lua_getfield(L, 3, "enabled");
            if (lua_isboolean(L, -1)) chain.enabled = lua_toboolean(L, -1) != 0;
            lua_pop(L, 1);
            lua_getfield(L, 3, "gravity");
            if (luabridge::isInstance<Vector3>(L, -1)) chain.gravity = luabridge::get<Vector3>(L, -1).value();
            lua_pop(L, 1);
            self->setChain(index, chain);
        })
        .endClass();
#endif //DISABLE_LUA_BINDINGS
}
