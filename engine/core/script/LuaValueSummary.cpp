// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

#include "LuaValueSummary.h"

#include "Scene.h"
#include "math/Quaternion.h"
#include "math/Vector2.h"
#include "math/Vector3.h"
#include "math/Vector4.h"

#include "lua.hpp"
#include "LuaBridge.h"

#include <algorithm>
#include <cstdio>

using namespace jasperengine;

namespace {

    std::string summaryNumber(lua_State* L, int index) {
        char text[48];
        if (lua_isinteger(L, index)) {
            std::snprintf(text, sizeof(text), "%lld", static_cast<long long>(lua_tointeger(L, index)));
        } else {
            std::snprintf(text, sizeof(text), "%.6g", static_cast<double>(lua_tonumber(L, index)));
        }
        return text;
    }

    std::string summaryQuoted(const char* text, size_t length, size_t maxBytes) {
        std::string out = "\"";
        out.append(text, std::min(length, maxBytes));
        if (length > maxBytes) out += "...";
        out += "\"";
        return out;
    }

    // a raw string field of the table at `index`, or ""
    std::string summaryRawString(lua_State* L, int index, const char* key) {
        index = lua_absindex(L, index);
        lua_pushstring(L, key);
        lua_rawget(L, index);
        std::string value = lua_type(L, -1) == LUA_TSTRING ? lua_tostring(L, -1) : "";
        lua_pop(L, 1);
        return value;
    }

    // the LuaBridge class name of a userdata ("" when it has none)
    std::string summaryBridgeType(lua_State* L, int index) {
        if (!lua_getmetatable(L, index)) return "";
        lua_rawgetp(L, -1, luabridge::detail::getTypeKey());
        std::string name = lua_type(L, -1) == LUA_TSTRING ? lua_tostring(L, -1) : "";
        lua_pop(L, 2);
        if (name.rfind("const ", 0) == 0) name.erase(0, 6);
        return name;
    }

    std::string summaryVector(const char* type, const float* values, int count) {
        std::string out = type;
        out += "(";
        for (int i = 0; i < count; i++) {
            char item[32];
            std::snprintf(item, sizeof(item), "%s%.4g", i ? ", " : "", static_cast<double>(values[i]));
            out += item;
        }
        return out + ")";
    }

    std::string summaryUserdata(lua_State* L, int index) {
        const std::string type = summaryBridgeType(L, index);
        if (type == "Vector3") {
            if (const Vector3* v = luabridge::detail::Userdata::get<Vector3>(L, index, true)) {
                const float values[] = {v->x, v->y, v->z};
                return summaryVector("Vector3", values, 3);
            }
        } else if (type == "Vector2") {
            if (const Vector2* v = luabridge::detail::Userdata::get<Vector2>(L, index, true)) {
                const float values[] = {v->x, v->y};
                return summaryVector("Vector2", values, 2);
            }
        } else if (type == "Vector4") {
            if (const Vector4* v = luabridge::detail::Userdata::get<Vector4>(L, index, true)) {
                const float values[] = {v->x, v->y, v->z, v->w};
                return summaryVector("Vector4", values, 4);
            }
        } else if (type == "Quaternion") {
            if (const Quaternion* q = luabridge::detail::Userdata::get<Quaternion>(L, index, true)) {
                const float values[] = {q->w, q->x, q->y, q->z};
                return summaryVector("Quaternion", values, 4);
            }
        }
        return type.empty() ? std::string("userdata") : type;
    }

    std::string summaryFunction(lua_State* L, int index) {
        lua_pushvalue(L, index);
        lua_Debug ar;
        if (!lua_getinfo(L, ">S", &ar)) return "function";
        if (ar.what && ar.what[0] == 'C') return "function (C)";
        return std::string("function ") + ar.short_src + ":" + std::to_string(ar.linedefined);
    }

    std::string summaryAt(lua_State* L, int index, const LuaValueSummary::Limits& limits, int depth);

    std::string summaryTable(lua_State* L, int index, const LuaValueSummary::Limits& limits, int depth) {
        const std::string instance = LuaValueSummary::instanceName(L, index);
        if (!instance.empty()) return instance;
        if (!lua_checkstack(L, 4)) return "{...}";
        size_t entries = 0;
        std::string out;
        lua_pushnil(L);
        while (lua_next(L, index) != 0) {
            if (depth > 0 && entries < limits.maxEntries) {
                out += entries ? ", " : "";
                if (lua_type(L, -2) == LUA_TSTRING) {
                    out += lua_tostring(L, -2);
                } else {
                    out += "[" + summaryAt(L, lua_gettop(L) - 1, limits, 0) + "]";
                }
                out += " = " + summaryAt(L, lua_gettop(L), limits, depth - 1);
            }
            entries++;
            lua_pop(L, 1);
            if (entries > 100000) {
                lua_pop(L, 1);
                break;
            }
        }
        if (depth <= 0) return "{" + std::to_string(entries) + "}";
        if (entries > limits.maxEntries) out += ", ... (" + std::to_string(entries) + ")";
        return "{" + out + "}";
    }

    std::string summaryAt(lua_State* L, int index, const LuaValueSummary::Limits& limits, int depth) {
        index = lua_absindex(L, index);
        switch (lua_type(L, index)) {
            case LUA_TNONE:
            case LUA_TNIL: return "nil";
            case LUA_TBOOLEAN: return lua_toboolean(L, index) ? "true" : "false";
            case LUA_TNUMBER: return summaryNumber(L, index);
            case LUA_TSTRING: {
                size_t length = 0;
                const char* text = lua_tolstring(L, index, &length);
                return summaryQuoted(text, length, limits.maxString);
            }
            case LUA_TTABLE: return summaryTable(L, index, limits, depth);
            case LUA_TUSERDATA: return summaryUserdata(L, index);
            case LUA_TLIGHTUSERDATA: return "lightuserdata";
            case LUA_TFUNCTION: return summaryFunction(L, index);
            case LUA_TTHREAD: return "thread";
            default: return lua_typename(L, lua_type(L, index));
        }
    }

}

std::string LuaValueSummary::describe(lua_State* L, int index, const Limits& limits) {
    if (!L || !lua_checkstack(L, 8)) return "?";
    const int top = lua_gettop(L);
    std::string text = summaryAt(L, index, limits, limits.depth);
    lua_settop(L, top);
    return text;
}

std::string LuaValueSummary::instanceName(lua_State* L, int index, void** scene, int64_t* entity) {
    if (!L || !lua_istable(L, index)) return "";
    index = lua_absindex(L, index);
    lua_pushstring(L, "entity");
    lua_rawget(L, index);
    const bool hasEntity = lua_isinteger(L, -1);
    const int64_t id = hasEntity ? static_cast<int64_t>(lua_tointeger(L, -1)) : 0;
    lua_pop(L, 1);
    // released (its GameObject destroyed, its scene unloaded): the scene it names may be gone, so
    // it is never read, not even to check its type (review finding 3)
    lua_pushstring(L, "__released");
    lua_rawget(L, index);
    const bool released = lua_toboolean(L, -1) != 0;
    lua_pop(L, 1);
    lua_pushstring(L, "scene");
    lua_rawget(L, index);
    const bool hasScene = lua_isuserdata(L, -1);
    Scene* owner = nullptr;
    if (hasScene && !released) {
        auto result = luabridge::get<Scene*>(L, -1);
        if (result) owner = result.value();
    }
    lua_pop(L, 1);
    if (!hasEntity || !hasScene || (!released && !owner)) return "";
    std::string className = summaryRawString(L, index, "__name");
    if (className.empty()) className = "Script";
    if (released) return className + " (released #" + std::to_string(id) + ")";
    if (scene) *scene = owner;
    if (entity) *entity = id;
    std::string name;
    if (owner->isEntityCreated(static_cast<Entity>(id))) name = owner->getEntityName(static_cast<Entity>(id));
    return className + " (" + (name.empty() ? std::string() : name + " ") + "#" + std::to_string(id) + ")";
}
