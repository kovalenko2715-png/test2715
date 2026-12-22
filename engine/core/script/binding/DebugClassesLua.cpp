// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

// Lua's Debug class (docs/specs/script-debugging.md R1-R4, R7, R21, R44): Debug Draw's shapes
// (debug/DebugDraw.h) and Debug.breakPlay() (script/LuaBreakpoints.h). The draw functions are
// lua_CFunctions: while Debug Draw is not active they return after one test, before reading an
// argument. Their signatures are tools/lua_api/parser.py's OVERRIDES. Lua is built as C: the
// errors are raised before any C++ object with a destructor lives in the frame.

#include "LuaBinding.h"
#include "LuaBreakpoints.h"
#include "debug/DebugDraw.h"

#include "Scene.h"
#include "math/Quaternion.h"
#include "math/Vector3.h"
#include "math/Vector4.h"

#include "lua.hpp"
#include "LuaBridge.h"

#include <cmath>
#include <cstring>

using namespace jasperengine;

namespace {

    template<typename T>
    bool debugValueAt(lua_State* L, int index, T& out) {
        if (!luabridge::isInstance<T>(L, index)) return false;
        auto result = luabridge::get<T>(L, index);
        if (!result) return false;
        out = result.value();
        return true;
    }

    Vector3 debugVectorArg(lua_State* L, int index, const char* function, const char* name) {
        Vector3 value;
        if (!debugValueAt<Vector3>(L, index, value)) {
            luaL_error(L, "%s: argument %d (%s) must be a Vector3, got %s", function, index, name, luaL_typename(L, index));
        }
        if (!std::isfinite(value.x) || !std::isfinite(value.y) || !std::isfinite(value.z)) {
            luaL_error(L, "%s: argument %d (%s) is not finite", function, index, name);
        }
        return value;
    }

    // [color] [duration] [depthTest] from `index`: a Vector4 or Vector3 colour or nil, a number or
    // nil, a boolean or nil
    void debugStyleArgs(lua_State* L, int index, const char* function, bool depthDefault, DebugDrawStyle& style) {
        style.depthTest = depthDefault;
        if (!lua_isnoneornil(L, index)) {
            Vector4 color;
            Vector3 rgb;
            if (debugValueAt<Vector4>(L, index, color)) {
                style.color = color;
            } else if (debugValueAt<Vector3>(L, index, rgb)) {
                style.color = Vector4(rgb.x, rgb.y, rgb.z, 1.0f);
            } else {
                luaL_error(L, "%s: argument %d (color) must be a Vector4 or Vector3 (red, green, blue[, alpha] from 0 to 1), got %s",
                           function, index, luaL_typename(L, index));
            }
        }
        if (!lua_isnoneornil(L, index + 1)) {
            if (lua_type(L, index + 1) != LUA_TNUMBER) {
                luaL_error(L, "%s: argument %d (duration) must be a number: 0 one fixed step, seconds, or -1 until the scene unloads",
                           function, index + 1);
            }
            const double duration = lua_tonumber(L, index + 1);
            if (!std::isfinite(duration) || (duration < 0.0 && duration != -1.0)) {
                luaL_error(L, "%s: argument %d (duration) must be 0 (one fixed step), a positive number of seconds or -1 (until the "
                              "scene unloads)", function, index + 1);
            }
            style.duration = static_cast<float>(duration);
        }
        if (!lua_isnoneornil(L, index + 2)) {
            if (!lua_isboolean(L, index + 2)) {
                luaL_error(L, "%s: argument %d (depthTest) must be a boolean", function, index + 2);
            }
            style.depthTest = lua_toboolean(L, index + 2) != 0;
        }
    }

    // the calling Lua line and its script's scene and GameObject (a method's self)
    Scene* debugCallerContext(lua_State* L, DebugDrawStyle& style) {
        lua_Debug ar;
        std::memset(&ar, 0, sizeof(ar));
        Scene* scene = nullptr;
        if (!lua_getstack(L, 1, &ar) || !lua_getinfo(L, "Sl", &ar)) return nullptr;
        style.source = DebugDraw::internSource(ar.source ? ar.source : "");
        style.line = ar.currentline;
        const char* name = lua_getlocal(L, &ar, 1);
        if (!name) return nullptr;
        if (std::strcmp(name, "self") == 0 && lua_istable(L, -1)) {
            lua_pushstring(L, "scene");
            lua_rawget(L, -2);
            if (lua_isuserdata(L, -1)) {
                auto result = luabridge::get<Scene*>(L, -1);
                if (result) scene = result.value();
            }
            lua_pop(L, 1);
            lua_pushstring(L, "entity");
            lua_rawget(L, -2);
            if (scene && lua_isinteger(L, -1)) style.entity = static_cast<Entity>(lua_tointeger(L, -1));
            lua_pop(L, 1);
        }
        lua_pop(L, 1);
        return scene;
    }

    // Debug.drawLine(from, to [, color] [, duration] [, depthTest])
    int luaDebugDrawLine(lua_State* L) {
        if (!DebugDraw::isActive()) return 0;
        const char* function = "Debug.drawLine";
        const Vector3 from = debugVectorArg(L, 1, function, "from");
        const Vector3 to = debugVectorArg(L, 2, function, "to");
        DebugDrawStyle style;
        debugStyleArgs(L, 3, function, true, style);
        Scene* scene = debugCallerContext(L, style);
        DebugDraw::line(scene, from, to, style);
        return 0;
    }

    // Debug.drawRay(origin, direction [, color] [, duration] [, depthTest])
    int luaDebugDrawRay(lua_State* L) {
        if (!DebugDraw::isActive()) return 0;
        const char* function = "Debug.drawRay";
        const Vector3 origin = debugVectorArg(L, 1, function, "origin");
        const Vector3 direction = debugVectorArg(L, 2, function, "direction");
        DebugDrawStyle style;
        debugStyleArgs(L, 3, function, true, style);
        Scene* scene = debugCallerContext(L, style);
        DebugDraw::ray(scene, origin, direction, style);
        return 0;
    }

    // Debug.drawWireBox(center, size [, rotation] [, color] [, duration] [, depthTest])
    int luaDebugDrawWireBox(lua_State* L) {
        if (!DebugDraw::isActive()) return 0;
        const char* function = "Debug.drawWireBox";
        const Vector3 center = debugVectorArg(L, 1, function, "center");
        const Vector3 size = debugVectorArg(L, 2, function, "size");
        Quaternion rotation = Quaternion::IDENTITY;
        int next = 3;
        if (debugValueAt<Quaternion>(L, 3, rotation)) {
            next = 4;
        }
        DebugDrawStyle style;
        debugStyleArgs(L, next, function, true, style);
        Scene* scene = debugCallerContext(L, style);
        DebugDraw::wireBox(scene, center, size, rotation, style);
        return 0;
    }

    // Debug.drawWireSphere(center, radius [, color] [, duration] [, depthTest])
    int luaDebugDrawWireSphere(lua_State* L) {
        if (!DebugDraw::isActive()) return 0;
        const char* function = "Debug.drawWireSphere";
        const Vector3 center = debugVectorArg(L, 1, function, "center");
        if (lua_type(L, 2) != LUA_TNUMBER || !(lua_tonumber(L, 2) >= 0.0) || !std::isfinite(lua_tonumber(L, 2))) {
            luaL_error(L, "%s: argument 2 (radius) must be a number 0 or more", function);
        }
        const float radius = static_cast<float>(lua_tonumber(L, 2));
        DebugDrawStyle style;
        debugStyleArgs(L, 3, function, true, style);
        Scene* scene = debugCallerContext(L, style);
        DebugDraw::wireSphere(scene, center, radius, style);
        return 0;
    }

    // Debug.drawText(position, text [, color] [, duration] [, depthTest = false])
    int luaDebugDrawText(lua_State* L) {
        if (!DebugDraw::isActive()) return 0;
        const char* function = "Debug.drawText";
        const Vector3 position = debugVectorArg(L, 1, function, "position");
        if (lua_type(L, 2) != LUA_TSTRING && lua_type(L, 2) != LUA_TNUMBER) {
            luaL_error(L, "%s: argument 2 (text) must be a string, got %s", function, luaL_typename(L, 2));
        }
        size_t length = 0;
        const char* text = lua_tolstring(L, 2, &length);
        DebugDrawStyle style;
        debugStyleArgs(L, 3, function, false, style);
        Scene* scene = debugCallerContext(L, style);
        DebugDraw::text(scene, position, std::string_view(text, length), style);
        return 0;
    }

    int luaDebugClear(lua_State*) {
        DebugDraw::clear();
        return 0;
    }

    int luaDebugBreakPlay(lua_State* L) {
        LuaBreakpoints::breakPlay(L);
        return 0;
    }

}

void LuaBinding::registerDebugClasses(lua_State* L) {
#ifndef DISABLE_LUA_BINDINGS
    // Script debugging: shapes drawn in the world for a while (Debug Draw) and Debug.breakPlay()
    luabridge::getGlobalNamespace(L)
        .beginClass<DebugDraw>("Debug")
        .addStaticFunction("drawLine", &luaDebugDrawLine)
        .addStaticFunction("drawRay", &luaDebugDrawRay)
        .addStaticFunction("drawWireBox", &luaDebugDrawWireBox)
        .addStaticFunction("drawWireSphere", &luaDebugDrawWireSphere)
        .addStaticFunction("drawText", &luaDebugDrawText)
        .addStaticFunction("clear", &luaDebugClear)
        .addStaticFunction("breakPlay", &luaDebugBreakPlay)
        .addStaticProperty("drawEnabled", [] () -> bool { return DebugDraw::isActive(); })
        .endClass();
#else
    (void)L;
#endif
}
