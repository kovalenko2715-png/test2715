// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// Lua's gameplay classes (docs/specs/S22-gameplay.md R41): InputActions (actions, maps,
// bindings, virtual controls, injection, rebinding and its overrides) and its event type.

#include "LuaBinding.h"

#include "lua.hpp"

#include "LuaBridge.h"
#include "LuaBridgeAddon.h"

#include "Log.h"
#include "input/InputActions.h"
#include "input/InputScheme.h"
#include "subsystem/GamepadCursor.h"
#if JASPERENGINE_HTMLUI
#include "input/InputVirtualControls.h"
#endif

#include <cmath>
#include <optional>
#include <string>
#include <vector>

using namespace jasperengine;

namespace {

    // a number (x) or a Vector2 at index
    Vector2 vectorArg(lua_State* L, int index){
        if (lua_type(L, index) == LUA_TNUMBER)
            return Vector2((float)lua_tonumber(L, index), 0.0f);
        auto value = luabridge::get<Vector2>(L, index);
        if (!value)
            luaL_argerror(L, index, "a number or a Vector2");
        return *value;
    }

    std::vector<std::string> stringList(lua_State* L, int index, const char* field){
        std::vector<std::string> list;
        lua_getfield(L, index, field);
        if (lua_istable(L, -1)){
            const lua_Integer count = (lua_Integer)lua_rawlen(L, -1);
            for (lua_Integer i = 1; i <= count; i++){
                lua_rawgeti(L, -1, i);
                if (lua_type(L, -1) == LUA_TSTRING)
                    list.push_back(lua_tostring(L, -1));
                lua_pop(L, 1);
            }
        }else if (lua_type(L, -1) == LUA_TSTRING){
            list.push_back(lua_tostring(L, -1));
        }
        lua_pop(L, 1);
        return list;
    }

    // InputActions.setBindingProcessorOverride(bindingId, {scale, invert, invertX, invertY}): a
    // player's sensitivity and invert (nil or {} removes it)
    int luaSetBindingProcessorOverride(lua_State* L){
        const std::string id = luaL_checkstring(L, 1);
        InputProcessorOverride player;
        if (lua_istable(L, 2)){
            lua_pushnil(L);
            while (lua_next(L, 2) != 0){
                const char* key = lua_type(L, -2) == LUA_TSTRING ? lua_tostring(L, -2) : "";
                const std::string name = key;
                if (name == "scale"){
                    if (lua_type(L, -1) != LUA_TNUMBER || !std::isfinite(lua_tonumber(L, -1)))
                        return luaL_error(L, "InputActions.setBindingProcessorOverride: scale must be a number");
                    player.scale = (float)lua_tonumber(L, -1);
                }else if (name == "invert" || name == "invertX" || name == "invertY"){
                    if (lua_type(L, -1) != LUA_TBOOLEAN)
                        return luaL_error(L, "InputActions.setBindingProcessorOverride: %s must be true or false", key);
                    const bool value = lua_toboolean(L, -1) != 0;
                    if (name == "invert") player.invert = value;
                    else if (name == "invertX") player.invertX = value;
                    else player.invertY = value;
                }else{
                    return luaL_error(L, "InputActions.setBindingProcessorOverride: the override has scale, invert, invertX and invertY, "
                                         "not '%s'", key);
                }
                lua_pop(L, 1);
            }
        }else if (!lua_isnoneornil(L, 2)){
            return luaL_error(L, "InputActions.setBindingProcessorOverride: argument 2 is a table {scale, invert, invertX, invertY} or nil");
        }
        if (!InputActions::getBinding(id).isValid())
            return luaL_error(L, "InputActions.setBindingProcessorOverride: no binding '%s' (binding ids: action:getBindings())", id.c_str());
        InputActions::setBindingProcessorOverride(id, player);
        return 0;
    }

    // the override as a table, nil without one
    int luaGetBindingProcessorOverride(lua_State* L){
        InputProcessorOverride player;
        if (!InputActions::getBindingProcessorOverride(luaL_checkstring(L, 1), player)){
            lua_pushnil(L);
            return 1;
        }
        lua_newtable(L);
        if (player.scale){
            lua_pushnumber(L, *player.scale);
            lua_setfield(L, -2, "scale");
        }
        if (player.invert){
            lua_pushboolean(L, *player.invert);
            lua_setfield(L, -2, "invert");
        }
        lua_pushboolean(L, player.invertX);
        lua_setfield(L, -2, "invertX");
        lua_pushboolean(L, player.invertY);
        lua_setfield(L, -2, "invertY");
        return 1;
    }

    const char* rebindStatusName(InputRebindStatus status){
        switch (status){
            case InputRebindStatus::COMPLETED: return "completed";
            case InputRebindStatus::CANCELED: return "canceled";
            case InputRebindStatus::TIMED_OUT: return "timed_out";
        }
        return "canceled";
    }

    // InputActions.startRebind(action, bindingId, {groups, exclude, cancel, timeout}, function(result) end)
    int luaStartRebind(lua_State* L){
        const std::string action = luaL_checkstring(L, 1);
        const std::string bindingId = luaL_checkstring(L, 2);
        InputRebindOptions options;
        if (lua_istable(L, 3)){
            options.groups = stringList(L, 3, "groups");
            options.exclude = stringList(L, 3, "exclude");
            lua_getfield(L, 3, "cancel");
            if (lua_type(L, -1) == LUA_TSTRING) options.cancel = lua_tostring(L, -1);
            else if (lua_type(L, -1) == LUA_TBOOLEAN && !lua_toboolean(L, -1)) options.cancel.clear();
            lua_pop(L, 1);
            lua_getfield(L, 3, "timeout");
            if (lua_type(L, -1) == LUA_TNUMBER) options.timeout = (float)lua_tonumber(L, -1);
            lua_pop(L, 1);
        }
        std::function<void(const InputRebindResult&)> callback;
        if (lua_isfunction(L, 4)){
            luabridge::LuaRef function = luabridge::LuaRef::fromStack(L, 4);
            callback = [function](const InputRebindResult& result){
                lua_State* state = function.state();
                luabridge::LuaRef table = luabridge::newTable(state);
                table["status"] = rebindStatusName(result.status);
                table["action"] = result.action;
                table["bindingId"] = result.bindingId;
                table["path"] = result.path;
                auto called = function(table);
                if (!called)
                    Log::error("InputActions.startRebind callback: %s", called.errorMessage().c_str());
            };
        }
        lua_pushboolean(L, InputActions::startRebind(action, bindingId, options, std::move(callback)));
        return 1;
    }

    // a list of {action, id, path, groups}
    int luaGetConflicts(lua_State* L){
        const std::vector<InputBindingInfo> conflicts = InputActions::getConflicts(luaL_checkstring(L, 1), luaL_checkstring(L, 2));
        lua_createtable(L, (int)conflicts.size(), 0);
        for (size_t i = 0; i < conflicts.size(); i++){
            lua_createtable(L, 0, 4);
            lua_pushstring(L, conflicts[i].action.c_str());
            lua_setfield(L, -2, "action");
            lua_pushstring(L, conflicts[i].id.c_str());
            lua_setfield(L, -2, "id");
            lua_pushstring(L, conflicts[i].path.c_str());
            lua_setfield(L, -2, "path");
            lua_createtable(L, (int)conflicts[i].groups.size(), 0);
            for (size_t g = 0; g < conflicts[i].groups.size(); g++){
                lua_pushstring(L, conflicts[i].groups[g].c_str());
                lua_rawseti(L, -2, (lua_Integer)g + 1);
            }
            lua_setfield(L, -2, "groups");
            lua_rawseti(L, -2, (lua_Integer)i + 1);
        }
        return 1;
    }

    int luaSetVirtual(lua_State* L){
        InputActions::setVirtual(luaL_checkstring(L, 1), vectorArg(L, 2));
        return 0;
    }

    int luaInject(lua_State* L){
        InputActions::inject(luaL_checkstring(L, 1), vectorArg(L, 2), (int)luaL_optinteger(L, 3, 1));
        return 0;
    }

}

void LuaBinding::registerGameplayClasses(lua_State *L){

    luabridge::getGlobalNamespace(L)
        .beginNamespace("InputActionPhase")
        .addVariable("WAITING", InputActionPhase::WAITING)
        .addVariable("STARTED", InputActionPhase::STARTED)
        .addVariable("PERFORMED", InputActionPhase::PERFORMED)
        .addVariable("CANCELED", InputActionPhase::CANCELED)
        .endNamespace();

    luabridge::getGlobalNamespace(L)
        .beginNamespace("InputActionType")
        .addVariable("BUTTON", InputActionType::BUTTON)
        .addVariable("AXIS", InputActionType::AXIS)
        .addVariable("VECTOR2", InputActionType::VECTOR2)
        .endNamespace();

    // the input scheme's names (InputActions.currentScheme == InputScheme.Touch)
    luabridge::getGlobalNamespace(L)
        .beginNamespace("InputScheme")
        .addVariable("KeyboardMouse", std::string("Keyboard&Mouse"))
        .addVariable("Gamepad", std::string("Gamepad"))
        .addVariable("Touch", std::string("Touch"))
        .endNamespace();

    luabridge::getGlobalNamespace(L)
        .beginNamespace("GamepadFamily")
        .addVariable("Generic", std::string("Generic"))
        .addVariable("Xbox", std::string("Xbox"))
        .addVariable("PlayStation", std::string("PlayStation"))
        .addVariable("Nintendo", std::string("Nintendo"))
        .endNamespace();

    luabridge::getGlobalNamespace(L)
        .beginClass<InputActionEvent>("InputActionEvent")
        .addProperty("action", &InputActionEvent::getAction)
        .addProperty("phase", &InputActionEvent::getPhase)
        .addProperty("value", &InputActionEvent::getValue)
        .addProperty("vector2", &InputActionEvent::getVector2)
        .addProperty("consumed", &InputActionEvent::isConsumed)
        .addFunction("consume", &InputActionEvent::consume)
        .endClass();

    // (not "FunctionSubscribe_V_IAE": that is upstream's (int, AnimationEvent) of the Vertex
    // Animator's instance events; one Lua name for two types asserts in LuaBridge's debug builds)
    luabridge::getGlobalNamespace(L)
        .beginClass<FunctionSubscribe<void(InputActionEvent&)>>("FunctionSubscribe_V_InputActionEvent")
        .addFunction("__call", &FunctionSubscribe<void(InputActionEvent&)>::call)
        .addFunction("call", &FunctionSubscribe<void(InputActionEvent&)>::call)
        .addFunction("add", (bool (FunctionSubscribe<void(InputActionEvent&)>::*)(const std::string&, lua_State*))&FunctionSubscribe<void(InputActionEvent&)>::add)
        .endClass();

    luabridge::getGlobalNamespace(L)
        .beginClass<InputBinding>("InputBinding")
        .addProperty("id", [] (const InputBinding* self) { return self->getId(); })
        .addProperty("path", &InputBinding::getPath)
        .addProperty("displayName", &InputBinding::getDisplayName)
        .addProperty("valid", &InputBinding::isValid)
        .addProperty("composite", &InputBinding::isComposite)
        .addProperty("overridden", &InputBinding::hasOverride)
        .addFunction("getDisplayName", &InputBinding::getDisplayName)
        .addFunction("getGroups", &InputBinding::getGroups)
        .addFunction("getParts", &InputBinding::getParts)
        .endClass();

    luabridge::getGlobalNamespace(L)
        .beginClass<InputAction>("InputAction")
        .addProperty("name", [] (const InputAction* self) { return self->getName(); })
        .addProperty("mapName", [] (const InputAction* self) { return self->getMapName(); })
        .addProperty("path", &InputAction::getPath)
        .addProperty("type", &InputAction::getType)
        .addProperty("phase", &InputAction::getPhase)
        .addProperty("consumedBy", &InputAction::getConsumedBy)
        .addFunction("readValue", &InputAction::readValue)
        .addFunction("readVector2", &InputAction::readVector2)
        .addFunction("isPressed", &InputAction::isPressed)
        .addFunction("wasPressedThisFrame", &InputAction::wasPressedThisFrame)
        .addFunction("wasReleasedThisFrame", &InputAction::wasReleasedThisFrame)
        .addFunction("getHeldTime", &InputAction::getHeldTime)
        .addFunction("getPhase", &InputAction::getPhase)
        .addFunction("getBindings", &InputAction::getBindings)
        .addProperty("onStarted", [] (InputAction* self) { return &self->onStarted; }, [] (InputAction* self, lua_State* L) { self->onStarted = L; })
        .addProperty("onPerformed", [] (InputAction* self) { return &self->onPerformed; }, [] (InputAction* self, lua_State* L) { self->onPerformed = L; })
        .addProperty("onCanceled", [] (InputAction* self) { return &self->onCanceled; }, [] (InputAction* self, lua_State* L) { self->onCanceled = L; })
        .endClass();

    luabridge::getGlobalNamespace(L)
        .beginClass<InputActionMap>("InputActionMap")
        .addProperty("name", [] (const InputActionMap* self) { return self->getName(); })
        .addProperty("valid", &InputActionMap::isValid)
        .addProperty("enabled", &InputActionMap::isEnabled, &InputActionMap::setEnabled)
        .addProperty("priority", &InputActionMap::getPriority, &InputActionMap::setPriority)
        .addProperty("gamepad", &InputActionMap::getGamepad, &InputActionMap::setGamepad)
        .addFunction("enable", &InputActionMap::enable)
        .addFunction("disable", &InputActionMap::disable)
        .addFunction("setGamepad", &InputActionMap::setGamepad)
        .addFunction("getActions", &InputActionMap::getActions)
        .endClass();

    luabridge::getGlobalNamespace(L)
        .beginClass<InputActions>("InputActions")
        .addStaticProperty("defaultDeadzone", &InputActions::getDefaultDeadzone, &InputActions::setDefaultDeadzone)
        .addStaticFunction("load", &InputActions::load)
        .addStaticFunction("loadDefault", &InputActions::loadDefault)
        .addStaticFunction("unload", &InputActions::unload)
        .addStaticFunction("isLoaded", &InputActions::isLoaded)
        .addStaticFunction("getAssetPath", [] () { return InputActions::getAssetPath(); })
        .addStaticFunction("get", &InputActions::get)
        .addStaticFunction("getMap", &InputActions::getMap)
        .addStaticFunction("getBinding", &InputActions::getBinding)
        .addStaticFunction("getActions", &InputActions::getActions)
        .addStaticFunction("getMapNames", &InputActions::getMapNames)
        .addStaticFunction("enableMap", &InputActions::enableMap)
        .addStaticFunction("isMapEnabled", &InputActions::isMapEnabled)
        .addStaticFunction("setMapPriority", &InputActions::setMapPriority)
        .addStaticFunction("getMapPriority", &InputActions::getMapPriority)
        .addStaticFunction("setGamepad", &InputActions::setGamepad)
        .addStaticFunction("getGamepad", &InputActions::getGamepad)
        .addStaticFunction("setVirtual", &luaSetVirtual)
        .addStaticFunction("getVirtual", &InputActions::getVirtual)
        .addStaticFunction("inject", &luaInject)
        .addStaticFunction("releaseInjected", &InputActions::releaseInjected)
        .addStaticFunction("startRebind", &luaStartRebind)
        .addStaticFunction("cancelRebind", &InputActions::cancelRebind)
        .addStaticFunction("isRebinding", &InputActions::isRebinding)
        .addStaticFunction("getConflicts", &luaGetConflicts)
        .addStaticFunction("getBindingPath", &InputActions::getBindingPath)
        .addStaticFunction("setOverride", &InputActions::setOverride)
        .addStaticFunction("removeOverride", &InputActions::removeOverride)
        .addStaticFunction("saveOverrides", &InputActions::saveOverrides)
        .addStaticFunction("loadOverrides", &InputActions::loadOverrides)
        .addStaticFunction("resetOverrides", &InputActions::resetOverrides)
        .addStaticFunction("setBindingProcessorOverride", &luaSetBindingProcessorOverride)
        .addStaticFunction("getBindingProcessorOverride", &luaGetBindingProcessorOverride)
        .addStaticFunction("removeBindingProcessorOverride", &InputActions::removeBindingProcessorOverride)
        .addStaticFunction("getBindingDisplayName", &InputActions::getBindingDisplayName)
        .addStaticFunction("getControlDisplayName", [] (const std::string& path) { return InputActions::getControlDisplayName(path, 0); })
        .addStaticFunction("isControlBound", &InputActions::isControlBound)
        // the input scheme (docs/mcp/guide/input.md "Input scheme")
        .addStaticProperty("currentScheme", &InputActions::getCurrentScheme)
        .addStaticProperty("currentPointer", &InputActions::getCurrentPointer)
        .addStaticProperty("gamepadFamily", &InputActions::getGamepadFamily)
        .addStaticProperty("lastGamepad", &InputActions::getLastGamepad)
        // function(scheme, previous): once per frame that switched the scheme (group names)
        .addStaticProperty("onSchemeChanged", [] () { return &InputSchemeTracker::onSchemeChanged; },
                           [] (lua_State* L) { InputSchemeTracker::onSchemeChanged = L; })
        // forces the scheme from the next frame (InputScheme.Gamepad...); nil: back to the device last used
        .addStaticFunction("setSchemeOverride", [] (std::optional<std::string> scheme, lua_State* L) {
            if (!InputActions::setSchemeOverride(scheme.value_or("")))
                luaL_error(L, "InputActions.setSchemeOverride: '%s' is not a scheme (InputScheme.KeyboardMouse, Gamepad, Touch or nil)",
                           scheme.value_or("").c_str());
        })
        // the forced scheme, nil when not forced
        .addStaticFunction("getSchemeOverride", [] () -> std::optional<std::string> {
            const std::string scheme = InputActions::getSchemeOverride();
            if (scheme.empty())
                return std::nullopt;
            return scheme;
        })
        // the display name of the action's first binding for the scheme (default: the current one): "Space",
        // "Cross", "Touch"; "" when it has none
        .addStaticFunction("getActionDisplayName", [] (const std::string& action, std::optional<std::string> scheme) {
            return InputActions::getActionDisplayName(action, scheme.value_or(""));
        })
        // the glyph key of that binding ("keyboard/space", "gamepad/playstation/cross"; docs/mcp/guide/input.md)
        .addStaticFunction("getActionGlyph", [] (const std::string& action, std::optional<std::string> scheme) {
            return InputActions::getActionGlyph(action, scheme.value_or(""));
        })
        .addStaticFunction("getBindingGlyph", &InputActions::getBindingGlyph)
#if JASPERENGINE_HTMLUI
        // on-screen controls: HTML UI elements as virtual/<name> sticks and buttons
        .addStaticFunction("bindVirtualStick", &InputVirtualControls::bindStick)
        .addStaticFunction("bindVirtualButton", &InputVirtualControls::bindButton)
        .addStaticFunction("unbindVirtualControl", &InputVirtualControls::unbind)
#endif
        .endClass();

    // the gamepad cursor (UIDocument.gamepadCursor; Project Settings > Input > Gamepad Cursor)
    luabridge::getGlobalNamespace(L)
        .beginClass<GamepadCursor>("GamepadCursor")
        // it shows: the scheme is Gamepad and a shown Gamepad Cursor document exists
        .addStaticFunction("isActive", &GamepadCursor::isActive)
        // canvas px; setting it warps the cursor (also while inactive: the next activation starts there)
        .addStaticProperty("position", &GamepadCursor::getPosition, &GamepadCursor::setPosition)
        // false hides it and leaves the sticks, A, B and the d-pad to the game and the focus
        .addStaticProperty("enabled", &GamepadCursor::isEnabled, &GamepadCursor::setEnabled)
        // canvas px/s at a 1080 px tall canvas, and wheel lines/s: this Play's values (the project's at start)
        .addStaticProperty("speed", &GamepadCursor::getSpeed, &GamepadCursor::setSpeed)
        .addStaticProperty("scrollSpeed", &GamepadCursor::getScrollSpeed, &GamepadCursor::setScrollSpeed)
        .endClass();
}
