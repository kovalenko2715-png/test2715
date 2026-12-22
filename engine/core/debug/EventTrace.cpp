// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

#include "debug/EventTrace.h"

#include "Engine.h"
#include "Scene.h"
#include "component/Transform.h"
#include "debug/DebugDraw.h"
#include "script/LuaValueSummary.h"

#include "lua.hpp"

#include <atomic>
#include <cstdio>
#include <cstring>

using namespace jasperengine;

namespace {

    std::atomic<bool> eventLinesOn{false};

    constexpr size_t EVENT_TRACE_MAX_LINE = 1024;
    constexpr float EVENT_LINE_SECONDS = 1.0f;

    const LuaValueSummary::Limits EVENT_ARG_LIMITS{24, 0, 0};

    std::string eventArgsOf(lua_State* L, int first, int count) {
        std::string out;
        for (int i = 0; i < count; i++) {
            if (i) out += ", ";
            out += LuaValueSummary::describe(L, first + i, EVENT_ARG_LIMITS);
            if (out.size() > 256) {
                out += ", ...";
                break;
            }
        }
        return out;
    }

    std::string eventTraceTime() {
        char text[32];
        std::snprintf(text, sizeof(text), "t=%.3f", Engine::getGameTime());
        return text;
    }

    // while a trace line is written: the log's own listeners (Log.onMessageReceived, an engine
    // event a script may listen to) run inside the write and are not traced again
    bool eventTraceWriting = false;

    void writeEventTrace(const std::string& line) {
        eventTraceWriting = true;
        Logger::write(LogLevel::Info, logCategoryEvents(), line.size() > EVENT_TRACE_MAX_LINE ? line.substr(0, EVENT_TRACE_MAX_LINE) : line, nullptr,
                      LogFlagLua | LogFlagNoBacktrace);
        eventTraceWriting = false;
    }

    // a script instance as `Class (Name #id)`, a table with a class name as `Class`
    std::string eventScriptName(lua_State* L, int index) {
        std::string name = LuaValueSummary::instanceName(L, index);
        if (!name.empty() || !lua_istable(L, index)) return name;
        lua_pushstring(L, "__name");
        lua_rawget(L, index);
        if (lua_type(L, -1) == LUA_TSTRING) name = lua_tostring(L, -1);
        lua_pop(L, 1);
        return name;
    }

    bool eventPositionOf(Scene* scene, int64_t entity, Vector3& out) {
        if (!scene || entity < 0 || !scene->isEntityCreated(static_cast<Entity>(entity))) return false;
        const Transform* transform = scene->findComponent<Transform>(static_cast<Entity>(entity));
        if (!transform) return false;
        out = transform->worldPosition;
        return true;
    }

}

bool EventTrace::developmentBuild() {
    return Engine::isDevelopmentBuild();
}

void EventTrace::setLogging(bool on) {
    Logger::setCategoryLevel(logCategoryEvents(), on ? LogLevel::Info : LogLevel::Warn);
}

void EventTrace::setDrawLines(bool draw) {
    eventLinesOn.store(draw, std::memory_order_relaxed);
}

bool EventTrace::isDrawLines() {
    return eventLinesOn.load(std::memory_order_relaxed);
}

EventTrace::Dispatch::Dispatch(lua_State* L, int eventIndex, int firstArg, int argCount, bool cancellable): cancellable(cancellable) {
    eventIndex = lua_absindex(L, eventIndex);
    args = eventArgsOf(L, firstArg, argCount);
    lua_Debug ar;
    std::memset(&ar, 0, sizeof(ar));
    if (!lua_getstack(L, 1, &ar) || !lua_getinfo(L, "Sl", &ar)) {
        sender = "(engine)";
        return;
    }
    // a method's self: the sender, and the field holding this Event on it
    const char* name = lua_getlocal(L, &ar, 1);
    if (name) {
        if (std::strcmp(name, "self") == 0 && lua_istable(L, -1)) {
            void* scene = nullptr;
            sender = LuaValueSummary::instanceName(L, -1, &scene, &senderEntity);
            if (sender.empty()) sender = eventScriptName(L, lua_gettop(L));
            senderScene = static_cast<Scene*>(scene);
            const int self = lua_gettop(L);
            lua_pushnil(L);
            while (lua_next(L, self) != 0) {
                if (lua_type(L, -2) == LUA_TSTRING && lua_rawequal(L, -1, eventIndex)) {
                    field = lua_tostring(L, -2);
                    lua_pop(L, 2);
                    break;
                }
                lua_pop(L, 1);
            }
            lua_settop(L, self);
        }
        lua_pop(L, 1);
    }
    if (sender.empty()) sender = std::string(ar.short_src) + ":" + std::to_string(ar.currentline);
}

void EventTrace::Dispatch::listener(lua_State* L, int ownerIndex, const std::string& name, Result result) {
    Target target;
    target.result = result;
    if (ownerIndex != 0) {
        void* scene = nullptr;
        const std::string owner = LuaValueSummary::instanceName(L, ownerIndex, &scene, &target.entity);
        target.scene = static_cast<Scene*>(scene);
        // "Class (Name #id):method" from the listener name "Class:method"
        const size_t colon = name.rfind(':');
        target.text = owner.empty() ? name : owner + (colon == std::string::npos ? std::string() : name.substr(colon));
    } else {
        target.text = name;
    }
    if (result == Result::Failed) target.text += " [failed]";
    else if (result == Result::Skipped) target.text += " [skipped]";
    targets.push_back(std::move(target));
}

void EventTrace::Dispatch::finish(bool cancelled, const std::string& cancelledBy) {
    std::string line = eventTraceTime() + " " + sender + "." + (field.empty() ? std::string(cancellable ? "CancellableEvent" : "Event") : field) +
                       "(" + args + ") ->";
    for (size_t i = 0; i < targets.size(); i++) line += (i ? ", " : " ") + targets[i].text;
    if (targets.empty()) line += " (no listener ran)";
    if (cancellable) line += cancelled ? "; cancelled by " + cancelledBy : "; went ahead";
    writeEventTrace(line);

    if (!isDrawLines() || !DebugDraw::isActive()) return;
    Vector3 from;
    if (!eventPositionOf(senderScene, senderEntity, from)) return;
    DebugDrawStyle label;
    label.duration = EVENT_LINE_SECONDS;
    label.depthTest = false;
    label.color = Vector4(1.0f, 1.0f, 1.0f, 1.0f);
    label.entity = senderEntity >= 0 ? static_cast<Entity>(senderEntity) : NULL_ENTITY;
    DebugDraw::text(senderScene, from, field.empty() ? "Event" : field, label);
    for (const Target& target : targets) {
        Vector3 to;
        if (target.scene != senderScene || !eventPositionOf(target.scene, target.entity, to)) continue;
        DebugDrawStyle style = label;
        style.depthTest = false;
        // green ran, yellow cancelled, red failed
        style.color = target.result == Result::Failed ? Vector4(1.0f, 0.2f, 0.2f, 1.0f)
                    : cancelled ? Vector4(1.0f, 0.85f, 0.1f, 1.0f) : Vector4(0.2f, 1.0f, 0.3f, 1.0f);
        DebugDraw::line(senderScene, from, to, style);
    }
}

void EventTrace::engineEvent(lua_State* L, int selfIndex, const char* method, int firstArg, int argCount) {
    if (eventTraceWriting) return;
    selfIndex = lua_absindex(L, selfIndex);
    const std::string owner = eventScriptName(L, selfIndex);
    writeEventTrace(eventTraceTime() + " engine event " + method + "(" + eventArgsOf(L, firstArg, argCount) + ") -> " +
          (owner.empty() ? std::string("Script") : owner) + ":" + method);
}

void EventTrace::failure(LogLevel level, const std::string& text) {
    // whatever the category's level: set above it (error, off), the failure goes to `lua`
    if (Logger::shouldLog(level, logCategoryEvents())) {
        Logger::write(level, logCategoryEvents(), text, nullptr, LogFlagLua | LogFlagNoBacktrace);
    } else {
        Logger::write(level, logCategoryLua(), "[events] " + text, nullptr, LogFlagLua | LogFlagNoBacktrace);
    }
}
