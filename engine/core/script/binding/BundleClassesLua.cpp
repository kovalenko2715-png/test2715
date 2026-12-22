// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// Lua's Bundles table (docs/specs/content-bundles.md R42): the game's content bundles, over
// bundle/Bundles.h. Bound with the Lua C API, so its stub is hand-written (stubs/Bundles.lua). A
// call that fails returns nil and an error table {code = ..., message = ...}; mount's callback
// gets (result, nil) or (nil, err), on the main thread.

#include "LuaBinding.h"
#include "lua.hpp"

#include "Log.h"
#include "bundle/Bundles.h"

#include <cstdint>
#include <cstring>
#include <map>
#include <memory>
#include <string>
#include <vector>

using namespace jasperengine;

namespace {

    void bundlesLuaStrings(lua_State* L, const std::vector<std::string>& values) {
        lua_createtable(L, static_cast<int>(values.size()), 0);
        for (size_t i = 0; i < values.size(); i++) {
            lua_pushlstring(L, values[i].data(), values[i].size());
            lua_rawseti(L, -2, static_cast<lua_Integer>(i + 1));
        }
    }

    void bundlesLuaData(lua_State* L, const std::map<std::string, std::string>& data) {
        lua_createtable(L, 0, static_cast<int>(data.size()));
        for (const auto& [key, value] : data) {
            lua_pushlstring(L, value.data(), value.size());
            lua_setfield(L, -2, key.c_str());
        }
    }

    void bundlesLuaField(lua_State* L, const char* name, const std::string& value) {
        lua_pushlstring(L, value.data(), value.size());
        lua_setfield(L, -2, name);
    }

    void bundlesLuaField(lua_State* L, const char* name, int64_t value) {
        lua_pushinteger(L, static_cast<lua_Integer>(value));
        lua_setfield(L, -2, name);
    }

    void bundlesLuaFlag(lua_State* L, const char* name, bool value) {
        lua_pushboolean(L, value);
        lua_setfield(L, -2, name);
    }

    // nil, {code, message}
    int bundlesLuaError(lua_State* L, const BundleError& error) {
        lua_pushnil(L);
        lua_createtable(L, 0, 2);
        bundlesLuaField(L, "code", error.code);
        bundlesLuaField(L, "message", error.message);
        return 2;
    }

    // the value already pushed, then {code, message} when this player has no bundles module
    // (Bundles::availability): a script that iterates the list still runs
    int bundlesLuaWithAvailability(lua_State* L) {
        const BundleError missing = Bundles::availability();
        if (!missing) return 1;
        lua_createtable(L, 0, 2);
        bundlesLuaField(L, "code", missing.code);
        bundlesLuaField(L, "message", missing.message);
        return 2;
    }

    void bundlesLuaInfo(lua_State* L, const BundleInfo& info) {
        lua_createtable(L, 0, 10);
        bundlesLuaField(L, "name", info.name);
        bundlesLuaField(L, "stamp", info.stamp);
        bundlesLuaField(L, "version", info.version);
        bundlesLuaField(L, "source", info.source);
        bundlesLuaField(L, "path", info.path);
        bundlesLuaField(L, "status", info.status);
        bundlesLuaField(L, "reason", info.reason);
        bundlesLuaData(L, info.data);
        lua_setfield(L, -2, "data");
        bundlesLuaStrings(L, info.scenes);
        lua_setfield(L, -2, "scenes");
        bundlesLuaStrings(L, info.privateModules);
        lua_setfield(L, -2, "privateModules");
    }

    // {path, instances, warnings, error?} per file
    void bundlesLuaReloads(lua_State* L, const std::vector<BundleReload>& reloads) {
        lua_createtable(L, static_cast<int>(reloads.size()), 0);
        for (size_t i = 0; i < reloads.size(); i++) {
            const BundleReload& reload = reloads[i];
            lua_createtable(L, 0, 4);
            bundlesLuaField(L, "path", reload.path);
            bundlesLuaField(L, "instances", static_cast<int64_t>(reload.instances));
            bundlesLuaStrings(L, reload.warnings);
            lua_setfield(L, -2, "warnings");
            if (!reload.error.empty()) bundlesLuaField(L, "error", reload.error);
            lua_rawseti(L, -2, static_cast<lua_Integer>(i + 1));
        }
    }

    // {name, stamp, reason, runningScenes} per bundle
    void bundlesLuaStopped(lua_State* L, const std::vector<BundleStopped>& bundles) {
        lua_createtable(L, static_cast<int>(bundles.size()), 0);
        for (size_t i = 0; i < bundles.size(); i++) {
            const BundleStopped& stopped = bundles[i];
            lua_createtable(L, 0, 4);
            bundlesLuaField(L, "name", stopped.name);
            bundlesLuaField(L, "stamp", stopped.stamp);
            bundlesLuaField(L, "reason", stopped.reason);
            bundlesLuaStrings(L, stopped.runningScenes);
            lua_setfield(L, -2, "runningScenes");
            lua_rawseti(L, -2, static_cast<lua_Integer>(i + 1));
        }
    }

    void bundlesLuaMountResult(lua_State* L, const BundleMountResult& result) {
        lua_createtable(L, 0, 14);
        bundlesLuaField(L, "name", result.name);
        bundlesLuaField(L, "stamp", result.stamp);
        bundlesLuaField(L, "status", result.status);
        bundlesLuaStrings(L, result.activated);
        lua_setfield(L, -2, "activated");
        bundlesLuaReloads(L, result.reloaded);
        lua_setfield(L, -2, "reloaded");
        bundlesLuaReloads(L, result.failedToReload);
        lua_setfield(L, -2, "failedToReload");
        bundlesLuaStrings(L, result.waitingForRestart);
        lua_setfield(L, -2, "waitingForRestart");
        bundlesLuaStrings(L, result.settingsWaitingForRestart);
        lua_setfield(L, -2, "settingsWaitingForRestart");
        bundlesLuaStopped(L, result.stopped);
        lua_setfield(L, -2, "stopped");
        bundlesLuaStopped(L, result.kept);
        lua_setfield(L, -2, "kept");
        bundlesLuaStrings(L, result.scenes);
        lua_setfield(L, -2, "scenes");
        bundlesLuaStrings(L, result.replaced);
        lua_setfield(L, -2, "replaced");
        if (!result.applies.empty()) bundlesLuaField(L, "applies", result.applies);
    }

    // result, or nil and the error
    int bundlesLuaMountReturn(lua_State* L, const BundleMountResult& result) {
        if (result.error) return bundlesLuaError(L, result.error);
        bundlesLuaMountResult(L, result);
        return 1;
    }

    int bundlesLuaList(lua_State* L) {
        const std::vector<BundleInfo> bundles = Bundles::list();
        lua_createtable(L, static_cast<int>(bundles.size()), 0);
        for (size_t i = 0; i < bundles.size(); i++) {
            bundlesLuaInfo(L, bundles[i]);
            lua_rawseti(L, -2, static_cast<lua_Integer>(i + 1));
        }
        return bundlesLuaWithAvailability(L);
    }

    int bundlesLuaGet(lua_State* L) {
        const std::optional<BundleInfo> found = Bundles::get(luaL_checkstring(L, 1));
        if (!found) lua_pushnil(L);
        else bundlesLuaInfo(L, *found);
        return bundlesLuaWithAvailability(L);
    }

    int bundlesLuaFileInfo(lua_State* L) {
        BundleFileInfo info;
        const BundleError error = Bundles::info(luaL_checkstring(L, 1), info);
        if (error) return bundlesLuaError(L, error);
        lua_createtable(L, 0, 12);
        bundlesLuaField(L, "name", info.name);
        bundlesLuaField(L, "stamp", info.stamp);
        bundlesLuaField(L, "version", info.version);
        bundlesLuaField(L, "platform", info.platform);
        bundlesLuaField(L, "shaderLanguage", info.shaderLanguage);
        bundlesLuaField(L, "downloadSize", static_cast<int64_t>(info.downloadSize));
        bundlesLuaField(L, "unpackedSize", static_cast<int64_t>(info.unpackedSize));
        bundlesLuaFlag(L, "locked", info.locked);
        bundlesLuaFlag(L, "compatible", info.compatible);
        bundlesLuaField(L, "reason", info.reason);
        bundlesLuaData(L, info.data);
        lua_setfield(L, -2, "data");
        bundlesLuaStrings(L, info.scenes);
        lua_setfield(L, -2, "scenes");
        return 1;
    }

    int bundlesLuaCompare(lua_State* L) {
        size_t size = 0;
        const char* text = luaL_checklstring(L, 1, &size);
        std::vector<BundleCompareRow> rows;
        BundleError error;
        // a data:// path, else the catalog file's bytes (which begin "JCAT")
        if (size > 7 && std::strncmp(text, "data://", 7) == 0) {
            error = Bundles::compareFile(std::string(text, size), rows);
        } else {
            error = Bundles::compare(std::vector<uint8_t>(reinterpret_cast<const uint8_t*>(text), reinterpret_cast<const uint8_t*>(text) + size), rows);
        }
        if (error) return bundlesLuaError(L, error);
        lua_createtable(L, static_cast<int>(rows.size()), 0);
        for (size_t i = 0; i < rows.size(); i++) {
            const BundleCompareRow& row = rows[i];
            lua_createtable(L, 0, 15);
            bundlesLuaField(L, "name", row.name);
            bundlesLuaField(L, "file", row.file);
            bundlesLuaField(L, "version", row.version);
            bundlesLuaField(L, "downloadSize", static_cast<int64_t>(row.downloadSize));
            bundlesLuaField(L, "unpackedSize", static_cast<int64_t>(row.unpackedSize));
            bundlesLuaField(L, "sha256", row.sha256);
            bundlesLuaField(L, "installedStamp", row.installedStamp);
            bundlesLuaField(L, "catalogStamp", row.catalogStamp);
            bundlesLuaFlag(L, "ownKey", row.ownKey);
            bundlesLuaField(L, "status", row.status);
            if (!row.code.empty()) bundlesLuaField(L, "code", row.code);
            if (!row.reason.empty()) bundlesLuaField(L, "reason", row.reason);
            if (!row.installedStatus.empty()) bundlesLuaField(L, "installedStatus", row.installedStatus);
            bundlesLuaField(L, "path", row.path);
            bundlesLuaData(L, row.data);
            lua_setfield(L, -2, "data");
            lua_rawseti(L, -2, static_cast<lua_Integer>(i + 1));
        }
        return 1;
    }

    // options.apply, options.key, options.remember
    BundleMountOptions bundlesLuaMountOptions(lua_State* L, int index) {
        BundleMountOptions options;
        if (!lua_istable(L, index)) return options;
        lua_getfield(L, index, "apply");
        if (!lua_isnil(L, -1)) {
            const char* apply = lua_tostring(L, -1);
            if (!apply || (std::strcmp(apply, "next_start") != 0 && std::strcmp(apply, "when_mounted") != 0))
                luaL_error(L, "Bundles: options.apply is \"next_start\" or \"when_mounted\"");
            options.apply = apply;
        }
        lua_pop(L, 1);
        lua_getfield(L, index, "key");
        if (lua_type(L, -1) == LUA_TSTRING) options.key = lua_tostring(L, -1);
        else if (!lua_isnil(L, -1)) luaL_error(L, "Bundles: options.key is the bundle's key, a string of 64 hex digits");
        lua_pop(L, 1);
        lua_getfield(L, index, "remember");
        options.remember = lua_toboolean(L, -1) != 0;
        lua_pop(L, 1);
        return options;
    }

    // callback(result, err) on the main thread, from the function at `index` (none: null)
    Bundles::MountCallback bundlesLuaCallback(lua_State* L, int index, const char* caller) {
        if (lua_isnoneornil(L, index)) return nullptr;
        luaL_checktype(L, index, LUA_TFUNCTION);
        lua_pushvalue(L, index);
        const int ref = luaL_ref(L, LUA_REGISTRYINDEX);
        const uint64_t state = LuaBinding::getLuaStateGeneration();
        return [ref, state, caller](const BundleMountResult& result) {
            lua_State* main = LuaBinding::getLuaState();
            // a Lua state made since the call does not hold this function
            if (!main || LuaBinding::getLuaStateGeneration() != state) return;
            lua_rawgeti(main, LUA_REGISTRYINDEX, ref);
            luaL_unref(main, LUA_REGISTRYINDEX, ref);
            if (result.error) {
                bundlesLuaError(main, result.error);
            } else {
                bundlesLuaMountResult(main, result);
                lua_pushnil(main);
            }
            if (LuaBinding::pcallWithTraceback(main, 2, 0) != LUA_OK) {
                LuaBinding::logLuaError("%s: the callback failed: %s", caller, LuaBinding::getLuaStackErrorString(main, -1).c_str());
                lua_pop(main, 1);
            }
        };
    }

    // Bundles.mount(path [, options] [, callback]): callback(result, err) on the main thread
    int bundlesLuaMount(lua_State* L) {
        const std::string path = luaL_checkstring(L, 1);
        int callbackIndex = 3;
        BundleMountOptions options;
        if (lua_isfunction(L, 2)) {
            callbackIndex = 2;
        } else {
            if (!lua_isnoneornil(L, 2)) luaL_checktype(L, 2, LUA_TTABLE);
            options = bundlesLuaMountOptions(L, 2);
        }
        Bundles::mount(path, options, bundlesLuaCallback(L, callbackIndex, "Bundles.mount"));
        return 0;
    }

    // Bundles.unlock(name, key [, options] [, callback]): options.remember, options.apply
    int bundlesLuaUnlock(lua_State* L) {
        const std::string name = luaL_checkstring(L, 1);
        const std::string key = luaL_checkstring(L, 2);
        BundleUnlockOptions options;
        int callbackIndex = 4;
        if (lua_isfunction(L, 3)) {
            callbackIndex = 3;
        } else if (lua_istable(L, 3)) {
            lua_getfield(L, 3, "remember");
            options.remember = lua_toboolean(L, -1) != 0;
            lua_pop(L, 1);
            lua_getfield(L, 3, "apply");
            if (!lua_isnil(L, -1)) {
                const char* apply = lua_tostring(L, -1);
                if (!apply || (std::strcmp(apply, "next_start") != 0 && std::strcmp(apply, "when_mounted") != 0))
                    luaL_error(L, "Bundles: options.apply is \"next_start\" or \"when_mounted\"");
                options.apply = apply;
            }
            lua_pop(L, 1);
        }
        return bundlesLuaMountReturn(L, Bundles::unlock(name, key, options, bundlesLuaCallback(L, callbackIndex, "Bundles.unlock")));
    }

    // true, or nil and the error
    int bundlesLuaDone(lua_State* L, const BundleError& error) {
        if (error) return bundlesLuaError(L, error);
        lua_pushboolean(L, 1);
        return 1;
    }

    int bundlesLuaForget(lua_State* L) {
        return bundlesLuaDone(L, Bundles::forget(luaL_checkstring(L, 1)));
    }

    int bundlesLuaRemove(lua_State* L) {
        return bundlesLuaDone(L, Bundles::remove(luaL_checkstring(L, 1)));
    }

    int bundlesLuaEnable(lua_State* L) {
        return bundlesLuaDone(L, Bundles::enable(luaL_checkstring(L, 1)));
    }

    int bundlesLuaMarkHealthy(lua_State* L) {
        lua_pushboolean(L, Bundles::markHealthy());
        return bundlesLuaWithAvailability(L);
    }

}

void LuaBinding::registerBundleClasses(lua_State* L){
#ifndef DISABLE_LUA_BINDINGS
    static const luaL_Reg functions[] = {
        {"list", bundlesLuaList},
        {"get", bundlesLuaGet},
        {"info", bundlesLuaFileInfo},
        {"compare", bundlesLuaCompare},
        {"mount", bundlesLuaMount},
        {"unlock", bundlesLuaUnlock},
        {"forget", bundlesLuaForget},
        {"remove", bundlesLuaRemove},
        {"enable", bundlesLuaEnable},
        {"markHealthy", bundlesLuaMarkHealthy},
        {nullptr, nullptr},
    };
    luaL_newlib(L, functions);
    lua_pushstring(L, Bundles::DIRECTORY);
    lua_setfield(L, -2, "directory");
    lua_setglobal(L, "Bundles");
#endif //DISABLE_LUA_BINDINGS
}
