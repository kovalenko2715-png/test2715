// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

// Script debugging (docs/specs/script-debugging.md R40, R41, D14): list_debug_draws reads the shapes
// scripts drew with Debug.draw* (and the event lines), with the Lua line that drew each;
// edit_breakpoints sets, clears and lists the user's Lua breakpoints and logpoints (their hits are
// in get_play_state). Group scripting.

#include "McpTools.h"
#include "PlayViewCommon.h"
#include "Project.h"
#include "debug/DebugDraw.h"
#include "mcp/McpCall.h"
#include "mcp/McpContext.h"
#include "mcp/McpRefs.h"
#include "mcp/McpRegistry.h"
#include "mcp/McpSchema.h"
#include "script/LuaBreakpoints.h"
#include "util/ScriptBreakpoints.h"

#include <algorithm>
#include <cmath>

namespace jasperengine::editor::mcp {
namespace {

using namespace schema;

Json vec3Json(const Vector3& v) {
    auto round = [](float value) { return std::round(static_cast<double>(value) * 1000.0) / 1000.0; };
    return Json::array({round(v.x), round(v.y), round(v.z)});
}

const char* kindName(DebugShapeKind kind) {
    switch (kind) {
        case DebugShapeKind::Line: return "line";
        case DebugShapeKind::Ray: return "ray";
        case DebugShapeKind::WireBox: return "wire_box";
        case DebugShapeKind::WireSphere: return "wire_sphere";
        case DebugShapeKind::Text: return "text";
    }
    return "line";
}

Json shapeJson(SceneProject* sceneProject, const DebugShape& shape) {
    Json item = {{"kind", kindName(shape.kind)}};
    switch (shape.kind) {
        case DebugShapeKind::Line:
        case DebugShapeKind::Ray:
            item["points"] = Json::array({vec3Json(shape.a), vec3Json(shape.b)});
            break;
        case DebugShapeKind::WireBox:
            item["center"] = vec3Json(shape.a);
            item["size"] = vec3Json(shape.b);
            if (shape.rotation.w != 1.0f || shape.rotation.x != 0.0f || shape.rotation.y != 0.0f || shape.rotation.z != 0.0f) {
                item["rotation"] = Json::array({shape.rotation.x, shape.rotation.y, shape.rotation.z, shape.rotation.w});
            }
            break;
        case DebugShapeKind::WireSphere:
            item["center"] = vec3Json(shape.a);
            item["radius"] = shape.b.x;
            break;
        case DebugShapeKind::Text:
            item["position"] = vec3Json(shape.a);
            item["text"] = shape.text;
            break;
    }
    item["color"] = Json::array({shape.color.x, shape.color.y, shape.color.z, shape.color.w});
    item["depth_test"] = shape.depthTest;
    if (shape.lifetime == DebugShapeLifetime::Timed) {
        item["remaining"] = std::round(DebugDraw::remaining(shape) * 1000.0) / 1000.0;
    } else {
        item["remaining"] = shape.lifetime == DebugShapeLifetime::Step ? "step" : shape.lifetime == DebugShapeLifetime::Frame ? "frame" : "scene";
    }
    if (shape.source) {
        std::string file = DebugDraw::sourceName(shape.source);
        if (!file.empty() && (file[0] == '@' || file[0] == '=')) file.erase(0, 1);
        item["source"] = {{"file", file}, {"line", shape.line}};
    }
    if (shape.entity != NULL_ENTITY && sceneProject->scene && sceneProject->scene->isEntityCreated(shape.entity)) {
        item["game_object"] = McpRefs::entityJson(sceneProject, shape.entity);
    }
    return item;
}

void listDebugDrawsTool(const CallPtr& call) {
    Project* project = call->ctx().project();
    const Json& args = call->args();
    std::string error;
    SceneProject* sceneProject = w3::resolveRuntimeScene(project, args.contains("scene") ? args["scene"] : Json(), error);
    if (!sceneProject) {
        call->fail(error);
        return;
    }
    const size_t maxItems = static_cast<size_t>(std::clamp<long long>(args.value("max_items", 100LL), 1, 500));
    std::vector<DebugShape> copies;
    DebugDraw::forEachShape(sceneProject->scene, [&](const DebugShape& shape) { copies.push_back(shape); });
    Json list = Json::array();
    // newest first
    for (auto it = copies.rbegin(); it != copies.rend() && list.size() < maxItems; ++it) list.push_back(shapeJson(sceneProject, *it));
    Json data = {{"scene", McpRefs::sceneJson(project, *sceneProject)},
                 {"shapes", list},
                 {"total", copies.size()},
                 {"overflow", DebugDraw::overflow(sceneProject->scene)},
                 {"lines", DebugDraw::lineCount(sceneProject->scene)},
                 {"active", DebugDraw::isActive()},
                 {"visible", DebugDraw::isVisible()}};
    std::string text = std::to_string(copies.size()) + " Debug Draw shape(s) live in \"" + sceneProject->name + "\"";
    if (copies.size() > list.size()) text += " (the newest " + std::to_string(list.size()) + " listed)";
    text += ".";
    if (copies.empty()) {
        data["next"] = DebugDraw::isActive()
            ? "No shape is live: a duration-0 shape lasts one frame (one fixed step when drawn in fixedUpdate). Give Debug.draw* "
              "a duration in seconds, or pause (play {action: \"pause\"}) right after the frame that draws."
            : "Debug Draw is off for this Play: set_project_settings {values: {\"debug.draw\": \"development\"}} (or \"always\"); "
              "it applies at once.";
        text += " " + data["next"].get<std::string>();
    } else if (!DebugDraw::isVisible()) {
        data["next"] = "The Game view's Gizmos are off, so these are not drawn: configure_game_view {debug_draw: true}.";
    }
    call->ok(text, data);
}

Json breakpointJson(Project* project, const ScriptBreakpoint& breakpoint) {
    Json item = {{"id", breakpoint.id}, {"file", breakpoint.file}, {"line", breakpoint.line}, {"enabled", breakpoint.enabled},
                 {"verified", project->getScriptBreakpoints().verified(ScriptBreakpoints::rootsOf(project), breakpoint)},
                 {"hits", LuaBreakpoints::hitsOf(breakpoint.id)}};
    if (!breakpoint.condition.empty()) item["condition"] = breakpoint.condition;
    if (!breakpoint.logMessage.empty()) item["log_message"] = breakpoint.logMessage;
    if (breakpoint.hitCount > 0) item["hit_count"] = breakpoint.hitCount;
    // the engine turned it off: its condition or a log expression failed or ran too long
    const std::string off = LuaBreakpoints::disabledReason(breakpoint.id);
    if (!off.empty()) {
        item["enabled"] = false;
        item["turned_off"] = off;
    }
    return item;
}

void editBreakpointsTool(const CallPtr& call) {
    Project* project = call->ctx().project();
    const Json& args = call->args();
    ScriptBreakpoints& breakpoints = project->getScriptBreakpoints();
    const std::string action = args.value("action", "");
    const std::string fileArg = args.value("file", "");
    const bool hasLine = args.contains("line") && args["line"].is_number_integer();
    const int line = hasLine ? args["line"].get<int>() : 0;
    std::string text;
    std::string next;

    if (action == "set") {
        if (fileArg.empty() || !hasLine) {
            call->fail("set needs file (a project .lua, e.g. scripts/Player.lua) and line (1-based).");
            return;
        }
        ScriptBreakpoint wanted;
        const std::string file = ScriptBreakpoints::normalizeFile(ScriptBreakpoints::rootsOf(project), fileArg);
        if (const ScriptBreakpoint* existing = breakpoints.find(file, line)) wanted = *existing;
        wanted.file = fileArg;
        wanted.line = line;
        if (args.contains("condition")) wanted.condition = args.value("condition", "");
        if (args.contains("log_message")) wanted.logMessage = args.value("log_message", "");
        if (args.contains("hit_count")) wanted.hitCount = args.value("hit_count", 0);
        if (args.contains("enabled")) wanted.enabled = args.value("enabled", true);
        std::string error;
        ScriptBreakpoint stored;
        if (!breakpoints.set(ScriptBreakpoints::rootsOf(project), wanted, error, &stored)) {
            call->fail(error + ".");
            return;
        }
        text = std::string(stored.logMessage.empty() ? "Breakpoint" : "Logpoint") + " set at " + stored.file + ":" + std::to_string(stored.line) + ".";
        next = stored.logMessage.empty()
            ? "Play (play {action: \"start\"}): the frame that reaches the line ends, then Play pauses; get_play_state's "
              "breakpoint_hits has the locals and traceback; play {action: \"resume\"} goes on."
            : "Play: each hit logs its message (read_console) and the game goes on.";
    } else if (action == "clear") {
        size_t removed = 0;
        if (!fileArg.empty() && hasLine) {
            const std::string file = ScriptBreakpoints::normalizeFile(ScriptBreakpoints::rootsOf(project), fileArg);
            if (!breakpoints.remove(file, line)) {
                call->fail("No breakpoint at " + file + ":" + std::to_string(line) + "; edit_breakpoints {action: \"list\"} shows them.");
                return;
            }
            removed = 1;
        } else if (!fileArg.empty()) {
            removed = breakpoints.removeFile(ScriptBreakpoints::normalizeFile(ScriptBreakpoints::rootsOf(project), fileArg));
        } else if (!hasLine) {
            removed = breakpoints.list().size();
            breakpoints.clear();
        } else {
            call->fail("clear: give file and line (one), file (its breakpoints) or neither (all).");
            return;
        }
        breakpoints.apply(ScriptBreakpoints::rootsOf(project));
        text = "Removed " + std::to_string(removed) + " breakpoint(s).";
    } else if (action == "list") {
        text = std::to_string(breakpoints.list().size()) + " breakpoint(s).";
    } else {
        call->fail("action: set, clear or list.");
        return;
    }
    if (action != "list") project->saveWorkspaceFile();

    Json list = Json::array();
    for (const ScriptBreakpoint& breakpoint : breakpoints.list()) list.push_back(breakpointJson(project, breakpoint));
    Json data = {{"breakpoints", list}};
    if (!next.empty()) data["next"] = next;
    for (const Json& item : list) {
        const std::string where = item["file"].get<std::string>() + ":" + std::to_string(item["line"].get<int>());
        if (item.contains("turned_off")) {
            data["next"] = where + " was turned off (" + item["turned_off"].get<std::string>() +
                           "): set it again with a condition that returns quickly without errors.";
            break;
        }
        if (!item.value("verified", true)) {
            data["next"] = where + " lost its line (the file changed): set it again on a line with code, or clear it.";
            break;
        }
    }
    call->ok(text, data);
}

}  // namespace

void registerScriptDebugTools(McpRegistry& registry) {
    {
        ToolDef tool;
        tool.name = "list_debug_draws";
        tool.group = "scripting";
        tool.title = "List Debug Draws";
        tool.description =
            "The Debug.draw* shapes of a playing scene, newest first, each with the Lua file and line that drew it. Checks a "
            "script's maths without a screenshot.";
        tool.inputSchema = object({
            {"scene", sceneRef()},
            {"max_items", withDefault(integer("", 1, 500), 100)}
        });
        tool.annotations.readOnly = true;
        tool.annotations.idempotent = true;
        tool.handler = listDebugDrawsTool;
        registry.addTool(std::move(tool));
    }

    {
        ToolDef tool;
        tool.name = "edit_breakpoints";
        tool.group = "scripting";
        tool.title = "Edit Breakpoints";
        tool.description =
            "Lua breakpoints and logpoints, per user: set one on a line with code, clear, or list. A hit pauses Play after its "
            "frame; get_play_state has the hits.";
        tool.inputSchema = object({
            {"action", stringEnum("", {"set", "clear", "list"})},
            {"file", string("Project-relative .lua path.")},
            {"line", integer("", 1, 1000000)},
            {"condition", string("Lua expression; acts only when true.")},
            {"log_message", string("Logs this, {expr} evaluated, without pausing.")},
            {"hit_count", integer("Acts from this hit on.", 0, 1000000)},
            {"enabled", boolean("")}
        }, {"action"});
        tool.annotations.idempotent = true;
        tool.activity = ToolActivity::Control;
        tool.handler = editBreakpointsTool;
        registry.addTool(std::move(tool));
    }
}

}  // namespace jasperengine::editor::mcp
