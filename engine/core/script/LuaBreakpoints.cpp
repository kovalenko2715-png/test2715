// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

#include "LuaBreakpoints.h"

#include "Engine.h"
#include "LuaBinding.h"
#include "LuaHooks.h"
#include "LuaValueSummary.h"
#include "debug/PlayBreak.h"
#include "log/Logger.h"

#include "lua.hpp"

#include <algorithm>
#include <cstring>
#include <deque>

using namespace jasperengine;

namespace {

    // a logpoint's message: literal text and {expression} parts, in order
    struct BreakpointLogPart {
        std::string text;
        bool expression = false;
        int ref = LUA_NOREF;   // the compiled expression
    };

    struct BreakpointEntry {
        LuaBreakpoint breakpoint;
        uint64_t hits = 0;
        // the engine turned it off (its condition failed or ran past its budget): why
        std::string disabledReason;
        // compiled once (D11), for the Lua state of that generation
        uint64_t generation = 0;
        int conditionRef = LUA_NOREF;
        int envRef = LUA_NOREF;
        std::vector<BreakpointLogPart> logParts;
    };

    std::vector<LuaBreakpoint> breakpointList;
    std::vector<BreakpointEntry> breakpointEntries;
    // lines with an enabled breakpoint (any file): the line event's first test
    std::vector<uint8_t> breakpointLines;
    std::deque<LuaBreakpointHit> breakpointHits;
    uint64_t breakpointHitTotal = 0;
    uint64_t nextBreakpointHitId = 1;
    bool breakpointsActive = false;
    // the thread conditions and expressions run on (their own budget hook), its state's generation
    int breakpointThreadRef = LUA_NOREF;
    uint64_t breakpointThreadGeneration = 0;
    int breakpointBudgetUsed = 0;

    constexpr int BREAKPOINT_LINE_EVENTS = LUA_MASKCALL | LUA_MASKRET | LUA_MASKLINE;
    constexpr int BREAKPOINT_CALL_EVENTS = LUA_MASKCALL | LUA_MASKRET;
    constexpr int BREAKPOINT_BUDGET_STEP = 1000;

    const LuaValueSummary::Limits BREAKPOINT_SNAPSHOT_LIMITS{64, 1, 8};

    void breakpointHook(lua_State* L, lua_Debug* ar);

    std::string breakpointFileOf(const char* source) {
        if (!source) return "";
        return source[0] == '@' || source[0] == '=' ? std::string(source + 1) : std::string(source);
    }

    // by content: a freed chunk's source string may be reused for another chunk's
    bool breakpointMatches(const BreakpointEntry& entry, const char* source) {
        if (!source) return false;
        for (const std::string& name : entry.breakpoint.sources) {
            if (std::strcmp(name.c_str(), source) == 0) return true;
        }
        return false;
    }

    // a function of this chunk may reach a line with an enabled breakpoint
    bool sourceHasBreakpoint(const char* source) {
        if (!source || source[0] != '@') return false;
        for (const BreakpointEntry& entry : breakpointEntries) {
            if (entry.breakpoint.enabled && breakpointMatches(entry, source)) return true;
        }
        return false;
    }

    void rebuildBreakpointLines() {
        breakpointLines.clear();
        bool any = false;
        for (const BreakpointEntry& entry : breakpointEntries) {
            const LuaBreakpoint& breakpoint = entry.breakpoint;
            if (!breakpoint.enabled || breakpoint.line <= 0) continue;
            if (breakpointLines.size() <= static_cast<size_t>(breakpoint.line)) breakpointLines.resize(static_cast<size_t>(breakpoint.line) + 1, 0);
            breakpointLines[static_cast<size_t>(breakpoint.line)] = 1;
            any = true;
        }
        if (any && breakpointsActive) {
            LuaHooks::arm(LuaHooks::Client::Breakpoints, BREAKPOINT_LINE_EVENTS, 0, breakpointHook);
        } else {
            LuaHooks::disarm(LuaHooks::Client::Breakpoints);
        }
    }

    void logBreakpointAt(LogLevel level, const std::string& file, int line, const std::string& text) {
        const LogSource where{file.c_str(), "", static_cast<uint32_t>(std::max(0, line))};
        Logger::write(level, logCategoryLua(), text, &where, LogFlagLua | LogFlagNoBacktrace);
    }

    // the frame's locals (temporaries left out), upvalues (_ENV left out) and self's fields
    void snapshotFrame(lua_State* L, lua_Debug* ar, LuaBreakpointHit& hit) {
        const int top = lua_gettop(L);
        if (!lua_checkstack(L, 8)) return;
        for (int n = 1; hit.locals.size() < LuaBreakpoints::MAX_LOCALS; n++) {
            const char* name = lua_getlocal(L, ar, n);
            if (!name) break;
            if (name[0] != '(') {
                hit.locals.emplace_back(name, LuaValueSummary::describe(L, -1, BREAKPOINT_SNAPSHOT_LIMITS));
                if (std::strcmp(name, "self") == 0 && lua_istable(L, -1) && hit.selfFields.empty()) {
                    const int self = lua_gettop(L);
                    lua_pushnil(L);
                    while (lua_next(L, self) != 0 && hit.selfFields.size() < LuaBreakpoints::MAX_SELF_FIELDS) {
                        if (lua_type(L, -2) == LUA_TSTRING) {
                            const char* field = lua_tostring(L, -2);
                            if (field[0] != '_') hit.selfFields.emplace_back(field, LuaValueSummary::describe(L, -1, LuaValueSummary::Limits{64, 0, 8}));
                        }
                        lua_pop(L, 1);
                    }
                    lua_settop(L, self);
                }
            }
            lua_pop(L, 1);
        }
        lua_settop(L, top);
        if (lua_getinfo(L, "f", ar)) {
            const int function = lua_gettop(L);
            for (int n = 1; hit.upvalues.size() < LuaBreakpoints::MAX_LOCALS; n++) {
                const char* name = lua_getupvalue(L, function, n);
                if (!name) break;
                if (name[0] && std::strcmp(name, "_ENV") != 0) hit.upvalues.emplace_back(name, LuaValueSummary::describe(L, -1, BREAKPOINT_SNAPSHOT_LIMITS));
                lua_pop(L, 1);
            }
        }
        lua_settop(L, top);
        luaL_traceback(L, L, nullptr, 0);
        size_t length = 0;
        const char* text = lua_tolstring(L, -1, &length);
        if (text) hit.traceback.assign(text, std::min(length, LuaBreakpoints::MAX_TRACEBACK));
        lua_settop(L, top);
    }

    void breakpointReleaseRef(lua_State* L, int& ref) {
        if (ref != LUA_NOREF && L) luaL_unref(L, LUA_REGISTRYINDEX, ref);
        ref = LUA_NOREF;
    }

    // the compiled forms of a state that is gone are dropped (their refs were the old state's)
    void breakpointEnsureGeneration(lua_State* L, BreakpointEntry& entry) {
        const uint64_t generation = LuaBinding::getLuaStateGeneration();
        if (entry.generation == generation) return;
        entry.generation = generation;
        entry.conditionRef = LUA_NOREF;
        entry.envRef = LUA_NOREF;
        for (BreakpointLogPart& part : entry.logParts) part.ref = LUA_NOREF;
        (void)L;
    }

    // `return (<expression>)` compiled once into a registry ref; false with the syntax error
    bool breakpointCompile(lua_State* L, const std::string& expression, int& ref, std::string& error) {
        if (ref != LUA_NOREF) return true;
        const std::string code = "return (" + expression + ")";
        if (luaL_loadbuffer(L, code.data(), code.size(), "=breakpoint") != LUA_OK) {
            error = lua_tostring(L, -1) ? lua_tostring(L, -1) : "does not compile";
            lua_pop(L, 1);
            return false;
        }
        ref = luaL_ref(L, LUA_REGISTRYINDEX);
        return true;
    }

    // the breakpoint's one environment table, emptied and filled with the frame's upvalues and
    // locals (a local shadows an upvalue of its name), reading _G for the rest: left on the stack
    void breakpointPushEnvironment(lua_State* L, lua_Debug* ar, BreakpointEntry& entry) {
        if (entry.envRef == LUA_NOREF) {
            lua_newtable(L);
            lua_newtable(L);
            lua_pushglobaltable(L);
            lua_setfield(L, -2, "__index");
            lua_setmetatable(L, -2);
            entry.envRef = luaL_ref(L, LUA_REGISTRYINDEX);
        }
        lua_rawgeti(L, LUA_REGISTRYINDEX, entry.envRef);
        const int env = lua_gettop(L);
        // emptied (setting an existing key to nil is allowed while traversing)
        lua_pushnil(L);
        while (lua_next(L, env) != 0) {
            lua_pop(L, 1);
            lua_pushvalue(L, -1);
            lua_pushnil(L);
            lua_rawset(L, env);
        }
        if (lua_getinfo(L, "f", ar)) {
            const int function = lua_gettop(L);
            for (int n = 1;; n++) {
                const char* name = lua_getupvalue(L, function, n);
                if (!name) break;
                if (name[0] && std::strcmp(name, "_ENV") != 0) {
                    lua_setfield(L, env, name);
                } else {
                    lua_pop(L, 1);
                }
            }
            lua_settop(L, env);
        }
        for (int n = 1;; n++) {
            const char* name = lua_getlocal(L, ar, n);
            if (!name) break;
            if (name[0] != '(') {
                lua_setfield(L, env, name);
            } else {
                lua_pop(L, 1);
            }
        }
    }

    void breakpointBudgetHook(lua_State* T, lua_Debug*) {
        breakpointBudgetUsed += BREAKPOINT_BUDGET_STEP;
        if (breakpointBudgetUsed > LuaBreakpoints::MAX_EXPRESSION_INSTRUCTIONS) {
            luaL_error(T, "ran past %d instructions", LuaBreakpoints::MAX_EXPRESSION_INSTRUCTIONS);
        }
    }

    // The thread the expressions run on: inside the line hook Lua runs no hook of L's, so a thread
    // of its own carries the budget (a hook the engine does not own: PATCHES.md 2 leaves it alone)
    lua_State* breakpointThread(lua_State* L) {
        const uint64_t generation = LuaBinding::getLuaStateGeneration();
        if (breakpointThreadRef != LUA_NOREF && breakpointThreadGeneration == generation) {
            lua_rawgeti(L, LUA_REGISTRYINDEX, breakpointThreadRef);
            lua_State* T = lua_tothread(L, -1);
            lua_pop(L, 1);
            if (T) return T;
        }
        lua_State* T = lua_newthread(L);
        breakpointThreadRef = luaL_ref(L, LUA_REGISTRYINDEX);
        breakpointThreadGeneration = generation;
        return T;
    }

    enum class BreakpointOutcome { Value, Error, OverBudget };

    // Runs a compiled expression with the frame's environment under the budget: its value is left
    // on L's stack (Value), or the error is given
    BreakpointOutcome breakpointRun(lua_State* L, lua_Debug* ar, BreakpointEntry& entry, int ref, std::string& error) {
        const int top = lua_gettop(L);
        breakpointPushEnvironment(L, ar, entry);
        lua_State* T = breakpointThread(L);
        lua_rawgeti(L, LUA_REGISTRYINDEX, ref);
        lua_pushvalue(L, top + 1);
        if (!lua_setupvalue(L, -2, 1)) lua_pop(L, 1);
        lua_xmove(L, T, 1);
        lua_settop(L, top);
        breakpointBudgetUsed = 0;
        lua_sethook(T, breakpointBudgetHook, LUA_MASKCOUNT, BREAKPOINT_BUDGET_STEP);
        int results = 0;
        const int status = lua_resume(T, L, 0, &results);
        if (status == LUA_OK) {
            if (results > 0) {
                lua_xmove(T, L, 1);
                lua_settop(T, 0);
            } else {
                lua_pushnil(L);
            }
            lua_sethook(T, nullptr, 0, 0);
            return BreakpointOutcome::Value;
        }
        const bool overBudget = breakpointBudgetUsed > LuaBreakpoints::MAX_EXPRESSION_INSTRUCTIONS;
        if (status == LUA_YIELD) {
            error = "it yielded";
        } else {
            error = lua_tostring(T, -1) ? lua_tostring(T, -1) : "error";
        }
        // ready for the next one
        lua_closethread(T, L);
        lua_sethook(T, nullptr, 0, 0);
        return overBudget ? BreakpointOutcome::OverBudget : BreakpointOutcome::Error;
    }

    void disableBreakpoint(BreakpointEntry& entry, const std::string& why) {
        entry.breakpoint.enabled = false;
        entry.disabledReason = why;
        for (LuaBreakpoint& stored : breakpointList) {
            if (stored.id == entry.breakpoint.id) stored.enabled = false;
        }
        logBreakpointAt(LogLevel::Warn, entry.breakpoint.file, entry.breakpoint.line,
                        "Breakpoint " + entry.breakpoint.file + ":" + std::to_string(entry.breakpoint.line) + " turned off: " + why);
    }

    // the logpoint's message parsed once: {{ and }} are braces
    void breakpointParseLog(BreakpointEntry& entry) {
        entry.logParts.clear();
        const std::string& message = entry.breakpoint.logMessage;
        std::string text;
        for (size_t i = 0; i < message.size();) {
            if ((message[i] == '{' || message[i] == '}') && i + 1 < message.size() && message[i + 1] == message[i]) {
                text += message[i];
                i += 2;
                continue;
            }
            if (message[i] != '{') {
                text += message[i++];
                continue;
            }
            const size_t close = message.find('}', i + 1);
            if (close == std::string::npos) {
                text += message.substr(i);
                break;
            }
            if (!text.empty()) entry.logParts.push_back({text, false, LUA_NOREF});
            text.clear();
            entry.logParts.push_back({message.substr(i + 1, close - i - 1), true, LUA_NOREF});
            i = close + 1;
        }
        if (!text.empty()) entry.logParts.push_back({text, false, LUA_NOREF});
    }

    // the message with each expression's value; false when one ran past its budget (turned off)
    bool breakpointInterpolate(lua_State* L, lua_Debug* ar, BreakpointEntry& entry, std::string& out) {
        out.clear();
        for (BreakpointLogPart& part : entry.logParts) {
            if (!part.expression) {
                out += part.text;
                continue;
            }
            std::string error;
            if (!breakpointCompile(L, part.text, part.ref, error)) {
                out += "{" + part.text + ": " + error + "}";
                continue;
            }
            const BreakpointOutcome outcome = breakpointRun(L, ar, entry, part.ref, error);
            if (outcome == BreakpointOutcome::OverBudget) {
                disableBreakpoint(entry, "its log message's {" + part.text + "} " + error);
                return false;
            }
            if (outcome == BreakpointOutcome::Error) {
                out += "{" + part.text + ": " + error + "}";
                continue;
            }
            if (lua_type(L, -1) == LUA_TSTRING) {
                out += lua_tostring(L, -1);
            } else {
                out += LuaValueSummary::describe(L, -1, BREAKPOINT_SNAPSHOT_LIMITS);
            }
            lua_pop(L, 1);
        }
        return true;
    }

    void keepBreakpointHit(LuaBreakpointHit&& hit) {
        breakpointHitTotal++;
        breakpointHits.push_back(std::move(hit));
        while (breakpointHits.size() > LuaBreakpoints::MAX_HITS) breakpointHits.pop_front();
    }

    std::string snapshotPairsText(const char* title, const std::vector<std::pair<std::string, std::string>>& values) {
        if (values.empty()) return "";
        std::string text = std::string("\n") + title + ":";
        for (const auto& [name, value] : values) text += "\n  " + name + " = " + value;
        return text;
    }

    LuaBreakpointHit makeBreakpointHit(lua_State* L, lua_Debug* ar, uint32_t breakpoint, const char* kind) {
        LuaBreakpointHit hit;
        hit.id = nextBreakpointHitId++;
        hit.breakpoint = breakpoint;
        hit.kind = kind;
        hit.file = breakpointFileOf(ar->source);
        hit.line = ar->currentline;
        if (lua_getinfo(L, "n", ar) && ar->name) hit.function = ar->name;
        hit.gameTime = Engine::getGameTime();
        hit.frame = Engine::getFrameIndex();
        return hit;
    }

    // false when the breakpoint was turned off
    bool actOnBreakpoint(lua_State* L, lua_Debug* ar, BreakpointEntry& entry) {
        breakpointEnsureGeneration(L, entry);
        const LuaBreakpoint& breakpoint = entry.breakpoint;
        if (!breakpoint.condition.empty()) {
            std::string error;
            if (!breakpointCompile(L, breakpoint.condition, entry.conditionRef, error)) {
                disableBreakpoint(entry, "its condition does not compile (" + error + ")");
                return false;
            }
            const BreakpointOutcome outcome = breakpointRun(L, ar, entry, entry.conditionRef, error);
            if (outcome != BreakpointOutcome::Value) {
                disableBreakpoint(entry, "its condition " + std::string(outcome == BreakpointOutcome::OverBudget ? "" : "failed: ") + error);
                return false;
            }
            const bool truthy = lua_toboolean(L, -1) != 0;
            lua_pop(L, 1);
            if (!truthy) return true;
        }
        entry.hits++;
        if (breakpoint.hitCount > 0 && entry.hits < static_cast<uint64_t>(breakpoint.hitCount)) return true;

        if (!breakpoint.logMessage.empty()) {
            if (entry.logParts.empty()) breakpointParseLog(entry);
            LuaBreakpointHit hit = makeBreakpointHit(L, ar, breakpoint.id, "log");
            hit.hit = entry.hits;
            if (!breakpointInterpolate(L, ar, entry, hit.message)) return false;
            logBreakpointAt(LogLevel::Info, hit.file, hit.line, hit.message);
            keepBreakpointHit(std::move(hit));
            return true;
        }

        LuaBreakpointHit hit = makeBreakpointHit(L, ar, breakpoint.id, "break");
        hit.hit = entry.hits;
        snapshotFrame(L, ar, hit);
        const bool pauses = PlayBreak::isEnabled();
        hit.message = "Breakpoint hit at " + hit.file + ":" + std::to_string(hit.line) +
                      (hit.function.empty() ? std::string() : " in " + hit.function) + " (hit " + std::to_string(hit.hit) + ")" +
                      (pauses ? ": Play pauses after this frame (the values below are as of this line)" : "");
        logBreakpointAt(LogLevel::Warn, hit.file, hit.line,
              hit.message + snapshotPairsText("locals", hit.locals) + snapshotPairsText("upvalues", hit.upvalues) + snapshotPairsText("self", hit.selfFields) +
              (hit.traceback.empty() ? std::string() : "\n" + hit.traceback));
        PlayBreak::request("breakpoint " + hit.file + ":" + std::to_string(hit.line), hit.id);
        keepBreakpointHit(std::move(hit));
        return true;
    }

    // line events only while the thread runs a function of a file that has a breakpoint (a
    // dispatcher between Lua and this hook keeps them on: setThreadMask then changes nothing)
    void breakpointWatch(lua_State* L, const char* source) {
        LuaHooks::setThreadMask(L, LuaHooks::Client::Breakpoints, sourceHasBreakpoint(source) ? BREAKPOINT_LINE_EVENTS : BREAKPOINT_CALL_EVENTS);
    }

    void breakpointHook(lua_State* L, lua_Debug* ar) {
        switch (ar->event) {
            case LUA_HOOKLINE: {
                const int line = ar->currentline;
                if (line <= 0 || static_cast<size_t>(line) >= breakpointLines.size() || !breakpointLines[static_cast<size_t>(line)]) return;
                if (!lua_getinfo(L, "S", ar)) return;
                bool turnedOff = false;
                for (BreakpointEntry& entry : breakpointEntries) {
                    if (!entry.breakpoint.enabled || entry.breakpoint.line != line || !breakpointMatches(entry, ar->source)) continue;
                    turnedOff = !actOnBreakpoint(L, ar, entry) || turnedOff;
                }
                if (turnedOff) rebuildBreakpointLines();
                return;
            }
            case LUA_HOOKCALL:
            case LUA_HOOKTAILCALL:
                if (lua_getinfo(L, "S", ar)) breakpointWatch(L, ar->source);
                return;
            case LUA_HOOKRET: {
                // the caller runs on
                lua_Debug caller;
                std::memset(&caller, 0, sizeof(caller));
                if (lua_getstack(L, 1, &caller) && lua_getinfo(L, "S", &caller)) {
                    breakpointWatch(L, caller.source);
                } else {
                    breakpointWatch(L, nullptr);
                }
                return;
            }
            default:
                return;
        }
    }

}

void LuaBreakpoints::set(const std::vector<LuaBreakpoint>& list) {
    lua_State* L = LuaBinding::getLuaState();
    std::vector<BreakpointEntry> next;
    next.reserve(list.size());
    for (const LuaBreakpoint& breakpoint : list) {
        BreakpointEntry entry;
        entry.breakpoint = breakpoint;
        for (BreakpointEntry& old : breakpointEntries) {
            if (old.breakpoint.id != breakpoint.id || old.breakpoint.line != breakpoint.line || old.breakpoint.file != breakpoint.file) continue;
            entry.hits = old.hits;
            // turned off by the engine and handed back unchanged: it stays off, with its reason
            if (!old.disabledReason.empty() && old.breakpoint.condition == breakpoint.condition &&
                old.breakpoint.logMessage == breakpoint.logMessage) {
                entry.disabledReason = old.disabledReason;
                entry.breakpoint.enabled = false;
            }
        }
        next.push_back(std::move(entry));
    }
    for (BreakpointEntry& old : breakpointEntries) {
        if (old.generation != LuaBinding::getLuaStateGeneration()) continue;
        breakpointReleaseRef(L, old.conditionRef);
        breakpointReleaseRef(L, old.envRef);
        for (BreakpointLogPart& part : old.logParts) breakpointReleaseRef(L, part.ref);
    }
    breakpointEntries = std::move(next);
    breakpointList = list;
    for (const BreakpointEntry& entry : breakpointEntries) {
        if (!entry.disabledReason.empty()) {
            for (LuaBreakpoint& stored : breakpointList) {
                if (stored.id == entry.breakpoint.id) stored.enabled = false;
            }
        }
    }
    rebuildBreakpointLines();
}

const std::vector<LuaBreakpoint>& LuaBreakpoints::list() {
    return breakpointList;
}

void LuaBreakpoints::setActive(bool active) {
    if (breakpointsActive == active) return;
    breakpointsActive = active;
    rebuildBreakpointLines();
}

bool LuaBreakpoints::isActive() {
    return breakpointsActive;
}

std::string LuaBreakpoints::disabledReason(uint32_t id) {
    for (const BreakpointEntry& entry : breakpointEntries) {
        if (entry.breakpoint.id == id) return entry.disabledReason;
    }
    return "";
}

uint64_t LuaBreakpoints::hitsOf(uint32_t id) {
    for (const BreakpointEntry& entry : breakpointEntries) {
        if (entry.breakpoint.id == id) return entry.hits;
    }
    return 0;
}

std::vector<LuaBreakpointHit> LuaBreakpoints::recentHits(size_t max) {
    const size_t first = breakpointHits.size() > max ? breakpointHits.size() - max : 0;
    return std::vector<LuaBreakpointHit>(breakpointHits.begin() + static_cast<std::ptrdiff_t>(first), breakpointHits.end());
}

uint64_t LuaBreakpoints::hitTotal() {
    return breakpointHitTotal;
}

void LuaBreakpoints::clearHits() {
    breakpointHits.clear();
    breakpointHitTotal = 0;
    for (BreakpointEntry& entry : breakpointEntries) entry.hits = 0;
}

bool LuaBreakpoints::codeLines(const std::string& code, const std::string& chunkName, std::set<int>& lines, std::string& error) {
    lines.clear();
    lua_State* S = luaL_newstate();
    if (!S) {
        error = "out of memory";
        return false;
    }
    bool ok = false;
    if (luaL_loadbuffer(S, code.data(), code.size(), chunkName.c_str()) != LUA_OK) {
        error = lua_tostring(S, -1) ? lua_tostring(S, -1) : "does not compile";
    } else {
        lua_getalllines(S);
        if (lua_istable(S, -1)) {
            lua_pushnil(S);
            while (lua_next(S, -2) != 0) {
                if (lua_isinteger(S, -2)) lines.insert(static_cast<int>(lua_tointeger(S, -2)));
                lua_pop(S, 1);
            }
        }
        ok = true;
    }
    lua_close(S);
    return ok;
}

int LuaBreakpoints::nearestCodeLine(const std::set<int>& lines, int line) {
    if (lines.empty()) return 0;
    auto after = lines.lower_bound(line);
    if (after == lines.end()) return *lines.rbegin();
    if (*after == line || after == lines.begin()) return *after;
    const int later = *after;
    const int earlier = *std::prev(after);
    return (later - line) <= (line - earlier) ? later : earlier;
}

void LuaBreakpoints::breakPlay(lua_State* L) {
    if (!PlayBreak::isEnabled()) return;
    lua_Debug ar;
    std::memset(&ar, 0, sizeof(ar));
    if (!lua_getstack(L, 1, &ar) || !lua_getinfo(L, "Sl", &ar)) {
        PlayBreak::request("Debug.breakPlay()", 0);
        return;
    }
    LuaBreakpointHit hit = makeBreakpointHit(L, &ar, 0, "break_play");
    snapshotFrame(L, &ar, hit);
    hit.message = "Debug.breakPlay() at " + hit.file + ":" + std::to_string(hit.line) + ": Play pauses after this frame";
    logBreakpointAt(LogLevel::Info, hit.file, hit.line, hit.message);
    PlayBreak::request("Debug.breakPlay() at " + hit.file + ":" + std::to_string(hit.line), hit.id);
    keepBreakpointHit(std::move(hit));
}
