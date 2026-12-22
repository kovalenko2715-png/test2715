// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

// check_level (docs/specs/S106-level-design.md R123, R124, R126, R128, R129, §6.7; the Scene Check,
// docs/specs/scene-check-presets-build-content.md R1-R5, R18; group core; agent guide
// docs/mcp/guide/tilemaps.md "Checking a level"): the rules of tilemap/LevelCheck.h on a scene, a Level
// World, a Level or a Grid, narrowed to the visible part or the selection (only). The result lists the
// findings {id, rule, status, kind, entity or layer and cells, message, fix, fixable, cant_fix}, a
// per-rule summary, the verdict and `next`; a FAIL verdict sets `cli_exit` 1, so
// `jasperengine-editor call check_level` exits non-zero on it (R126). fix previews a fix plan; the
// same call with output: true applies it as one undo step and checks again.

#include "McpTools.h"
#include "LevelCheckTools.h"

#include "mcp/McpCall.h"
#include "mcp/McpContext.h"
#include "mcp/McpRefs.h"
#include "mcp/McpRegistry.h"
#include "mcp/McpSchema.h"
#include "mcp/McpServer.h"

#include "Project.h"
#include "component/GridComponent.h"
#include "component/LevelComponent.h"
#include "component/LevelWorldComponent.h"
#include "tilemap/LevelCheck.h"

#include <algorithm>
#include <string>
#include <vector>

namespace jasperengine::editor::mcp {

namespace levelchecktools {

namespace {

    namespace lc = jasperengine::editor::levelcheck;

    // the findings a result lists (the counts cover them all)
    constexpr size_t kFindingsListed = 100;
    // the findings the text summary names
    constexpr size_t kFindingsInText = 10;

    struct Problem {
        std::string kind;
        std::string field;
        std::string message;
        std::string fix;
    };

    void failProblem(const CallPtr& call, const Problem& p) {
        Json error = {{"kind", p.kind}, {"message", p.message}, {"fix", p.fix}};
        if (!p.field.empty()) error["field"] = p.field;
        call->fail("check_level did not run: " + p.kind + ": " + p.message + " Fix: " + p.fix, Json{{"errors", Json::array({error})}});
    }

    bool has(const Json& args, const char* key) {
        return args.is_object() && args.contains(key) && !args[key].is_null();
    }

    // the scene's Level Worlds, Levels and Grids, for an error's fix
    std::string scopeChoices(SceneProject* sceneProject) {
        Scene* scene = sceneProject->scene;
        std::string names;
        size_t listed = 0;
        for (Entity entity : sceneProject->entities) {
            if (!scene->isEntityCreated(entity)) continue;
            const bool scope = scene->findComponent<LevelWorldComponent>(entity) || scene->findComponent<LevelComponent>(entity) ||
                               scene->findComponent<GridComponent>(entity);
            if (!scope) continue;
            if (listed++ == 8) {
                names += ", ...";
                break;
            }
            names += (names.empty() ? "" : ", ") + McpRefs::entityPath(sceneProject, entity);
        }
        return names.empty() ? "the scene has none: omit entity to check the whole scene" : "the scene's: " + names + "; or omit entity for the whole scene";
    }

    Json cellsJson(const std::vector<CellCoord>& cells) {
        Json list = Json::array();
        for (const CellCoord& cell : cells) list.push_back(Json::array({cell.x, cell.y}));
        return list;
    }

    Json findingJson(SceneProject* sceneProject, const lc::Finding& finding) {
        Json out = {{"id", finding.id}, {"rule", finding.rule}, {"status", lc::statusName(finding.status)}, {"kind", finding.kind}};
        if (finding.entity != NULL_ENTITY) out["entity"] = McpRefs::entityJson(sceneProject, finding.entity);
        if (!finding.property.empty()) out["property"] = finding.property;
        if (finding.layer != NULL_ENTITY) {
            out["layer"] = McpRefs::entityJson(sceneProject, finding.layer);
            out["cells"] = cellsJson(finding.cells);
            out["cell_count"] = finding.cellCount;
        }
        if (finding.otherLayer != NULL_ENTITY)
            out["other"] = {{"layer", McpRefs::entityJson(sceneProject, finding.otherLayer)}, {"cells", cellsJson(finding.otherCells)}};
        if (finding.nearest) out["nearest"] = Json::array({finding.nearest->x, finding.nearest->y});
        out["message"] = finding.message;
        out["fix"] = finding.fix;
        out["fixable"] = finding.fixable();
        if (!finding.fixable()) out["cant_fix"] = finding.fix;
        return out;
    }

    void checkLevelTool(const CallPtr& call) {
        const Json& args = call->args();
        Project* project = call->ctx().project();
        std::string error;
        SceneProject* sceneProject = McpRefs::resolveScene(project, has(args, "scene") ? args["scene"] : Json(nullptr), error);
        if (!sceneProject) {
            failProblem(call, {"invalid_value", "scene", error, "pass an open scene's id, name or path (list_scenes)"});
            return;
        }
        if (!sceneProject->scene) {
            failProblem(call, {"invalid_value", "scene", McpRefs::notOpenError(project, *sceneProject), "open_scene first"});
            return;
        }

        lc::Options options;
        if (has(args, "entity")) {
            options.scope = McpRefs::resolveEntity(sceneProject, args["entity"], error);
            if (options.scope == NULL_ENTITY) {
                failProblem(call, {"unknown_level", "entity", error, "pass a Level World, a Level or a Grid: " + scopeChoices(sceneProject)});
                return;
            }
        }
        if (has(args, "rules")) {
            if (!args["rules"].is_array()) {
                failProblem(call, {"invalid_value", "rules", "rules is a list of rule names", "pass e.g. [\"references\", \"reachable\"]"});
                return;
            }
            for (const Json& rule : args["rules"]) {
                if (!rule.is_string()) {
                    failProblem(call, {"invalid_value", "rules", "a rule is named by a string", "pass e.g. [\"references\", \"reachable\"]"});
                    return;
                }
                options.rules.push_back(rule.get<std::string>());
            }
        }
        if (has(args, "only")) {
            if (!args["only"].is_string() || !lc::onlyFromName(args["only"].get<std::string>(), options.only)) {
                failProblem(call, {"invalid_value", "only", "only is \"scene\", \"visible\" or \"selection\"", "use one of: scene, visible, selection"});
                return;
            }
        }
        if (has(args, "epsilon")) {
            if (!args["epsilon"].is_number() || args["epsilon"].get<double>() < 0.0 || args["epsilon"].get<double>() > 1000.0) {
                failProblem(call, {"invalid_value", "epsilon", "epsilon is a number from 0 to 1000", "pass e.g. 0.001"});
                return;
            }
            options.epsilon = (float)args["epsilon"].get<double>();
        }
        std::vector<std::string> fixes;
        if (has(args, "fix")) {
            if (!args["fix"].is_array()) {
                failProblem(call, {"invalid_value", "fix", "fix is a list of finding ids, rule ids or \"all\"", "pass e.g. [\"all\"]"});
                return;
            }
            for (const Json& item : args["fix"]) {
                if (!item.is_string()) {
                    failProblem(call, {"invalid_value", "fix", "a fix is named by a string", "pass finding ids, rule ids or \"all\""});
                    return;
                }
                fixes.push_back(item.get<std::string>());
            }
        }
        if (has(args, "output") && !args["output"].is_boolean()) {
            failProblem(call, {"invalid_value", "output", "output must be true or false", "output: true applies the fix"});
            return;
        }
        const bool output = has(args, "output") && args["output"].get<bool>();
        if (output && fixes.empty()) {
            failProblem(call, {"invalid_value", "output", "output applies a fix, and no fix was given", "add fix: [\"all\"] (or finding ids, rule ids), first without output to preview"});
            return;
        }
        if (output && project->isAnyScenePlaying()) {
            failProblem(call, {"not_while_playing", "output", "fixes are not applied while a scene plays (the check works)",
                               "stop play first (play {action: \"stop\"}), then call again with output"});
            return;
        }
        // a fix edits the scene: the busy policy of an edit (the check itself always runs)
        if (output) {
            const std::string busy = McpServer::get().busyRefusal(ToolActivity::Edit);
            if (!busy.empty()) {
                call->fail(busy);
                return;
            }
        }
        const bool reachable = std::find(options.rules.begin(), options.rules.end(), "reachable") != options.rules.end();
        for (const char* key : {"movement", "start", "targets"}) {
            if (has(args, key) && !reachable) {
                failProblem(call, {"invalid_value", key, std::string(key) + " is for the reachable rule, which runs only when named",
                                   "add \"reachable\" to rules (the other rules then run only if listed too)"});
                return;
            }
        }
        if (has(args, "movement")) {
            const Json& movement = args["movement"];
            if (!movement.is_object()) {
                failProblem(call, {"invalid_value", "movement", "movement is an object", "pass {\"mode\": \"platformer\", \"jump_height\": 3, \"jump_distance\": 4}"});
                return;
            }
            if (has(movement, "mode") && (!movement["mode"].is_string() || !lc::movementModeFromName(movement["mode"].get<std::string>(), options.movement.mode))) {
                failProblem(call, {"invalid_value", "movement.mode", "movement.mode is \"platformer\" or \"top_down\"", "use one of: platformer, top_down"});
                return;
            }
            for (const char* key : {"jump_height", "jump_distance"}) {
                if (!has(movement, key)) continue;
                if (!movement[key].is_number_integer() || movement[key].get<long long>() < 0 || movement[key].get<long long>() > 64) {
                    failProblem(call, {"invalid_value", std::string("movement.") + key, std::string(key) + " is a whole number of cells from 0 to 64",
                                       "pass a cell count, e.g. 3"});
                    return;
                }
                (std::string(key) == "jump_height" ? options.movement.jumpHeight : options.movement.jumpDistance) = (int)movement[key].get<long long>();
            }
        }
        if (has(args, "start")) {
            options.start = McpRefs::resolveEntity(sceneProject, args["start"], error);
            if (options.start == NULL_ENTITY) {
                failProblem(call, {"unresolved_reference", "start", error, "pass the start object's path or id (get_tilemap include_tiles lists the objects)"});
                return;
            }
        }
        if (has(args, "targets")) {
            if (!McpRefs::resolveEntities(sceneProject, args["targets"], options.targets, error)) {
                failProblem(call, {"unresolved_reference", "targets", error, "pass the targets' paths or ids (get_tilemap include_tiles lists the objects)"});
                return;
            }
        }

        lc::Result result = lc::run(project, sceneProject->id, options);
        if (!result.ok()) {
            Problem p{result.error.kind, result.error.field, result.error.message, result.error.fix};
            if (p.kind == "unknown_level") p.fix += ": " + scopeChoices(sceneProject);
            failProblem(call, p);
            return;
        }

        // R3: the plan on this run; output applies it as one undo step and checks again
        Json fixData;
        std::string fixText;
        std::string fixNext;
        if (!fixes.empty()) {
            const lc::FixPlan plan = lc::planFixes(result, fixes);
            if (!plan.unknown.empty()) {
                std::string ids;
                for (size_t i = 0; i < result.findings.size() && i < 10; i++) ids += (ids.empty() ? "" : ", ") + result.findings[i].id;
                if (result.findings.size() > 10) ids += ", ...";
                failProblem(call, {"not_found", "fix", "\"" + plan.unknown.front() + "\" matches no finding of the current state",
                                   "fix by a finding id of this check, a rule id or \"all\"; ids from this check: " + (ids.empty() ? std::string("none") : ids)});
                return;
            }
            Json planned = Json::array();
            for (const lc::FixAction& fix : plan.fixes) planned.push_back({{"id", fix.id}, {"action", fix.action}});
            Json notFixable = Json::array();
            for (const auto& [id, reason] : plan.notFixable) notFixable.push_back({{"id", id}, {"reason", reason}});
            fixData["fix_plan"] = planned;
            if (!notFixable.empty()) fixData["not_fixable"] = notFixable;
            if (!output) {
                fixText = " Fix plan: " + std::to_string(plan.count()) + " fix(es); nothing changed.";
                fixNext = plan.fixes.empty() ? "Nothing to apply: the selected findings need a person (not_fixable says what to do)."
                                             : "Preview only, nothing changed: the same call with output: true applies these " +
                                                   std::to_string(plan.count()) + " fix(es) as one undo step.";
            } else if (plan.fixes.empty()) {
                fixText = " Nothing applied: the selected findings need a person.";
                fixNext = "Fix the not_fixable findings by hand (each one's reason says how).";
            } else {
                const std::string stepName = lc::fixStepName(result, plan);
                std::string error;
                if (!lc::applyFixes(project, sceneProject->id, result, plan, error)) {
                    failProblem(call, {"apply_failed", "fix", error, "call check_level again and fix from its result"});
                    return;
                }
                Json fixed = Json::array();
                for (const lc::FixAction& fix : plan.fixes) fixed.push_back(fix.id);
                fixData["applied"] = {{"undo_step", stepName}, {"fixed", fixed}};
                fixText = " Applied " + std::to_string(plan.count()) + " fix(es) as \"" + stepName + "\" (one undo step); checked again:";
                result = lc::run(project, sceneProject->id, options);
            }
        }

        Json scope = {{"kind", lc::scopeKindName(result.scopeKind)}};
        if (options.only != lc::Only::Scene) scope["only"] = lc::onlyName(options.only);
        if (options.scope != NULL_ENTITY) scope["entity"] = McpRefs::entityJson(sceneProject, options.scope);
        Json rules = Json::array();
        std::string ruleText;
        for (const lc::RuleSummary& rule : result.rules) {
            rules.push_back({{"rule", rule.rule}, {"status", lc::statusName(rule.status)}, {"findings", rule.findings}});
            ruleText += (ruleText.empty() ? "" : ", ") + rule.rule + " " + lc::statusName(rule.status);
        }
        Json findings = Json::array();
        for (size_t i = 0; i < result.findings.size() && i < kFindingsListed; i++) findings.push_back(findingJson(sceneProject, result.findings[i]));
        const size_t fails = result.count(lc::Status::Fail), warns = result.count(lc::Status::Warn);
        Json data = {{"scene", {{"id", sceneProject->id}, {"name", sceneProject->name}}},
                     {"scope", scope},
                     {"verdict", lc::statusName(result.verdict)},
                     {"counts", {{"fail", fails}, {"warn", warns}}},
                     {"rules", rules},
                     {"findings", findings}};
        if (result.findings.size() > kFindingsListed) data["findings_omitted"] = result.findings.size() - kFindingsListed;
        for (auto it = fixData.begin(); fixData.is_object() && it != fixData.end(); ++it) data[it.key()] = it.value();
        if (result.start != NULL_ENTITY) {
            data["start"] = McpRefs::entityJson(sceneProject, result.start);
            if (result.startCell) data["start"]["cell"] = Json::array({result.startCell->x, result.startCell->y});
        }

        const std::string where = options.scope != NULL_ENTITY ? "\"" + McpRefs::entityPath(sceneProject, options.scope) + "\"" : "scene \"" + sceneProject->name + "\"";
        std::string text = "check_level " + where + ":" + fixText + " " + lc::statusName(result.verdict) + ", " + std::to_string(fails) + " FAIL, " +
                           std::to_string(warns) + " WARN (" + ruleText + ").";
        for (size_t i = 0; i < result.findings.size() && i < kFindingsInText; i++) {
            const lc::Finding& finding = result.findings[i];
            text += std::string("\n- ") + lc::statusName(finding.status) + " " + finding.id + ": " + finding.message;
        }
        if (result.findings.size() > kFindingsInText) text += "\n- ... " + std::to_string(result.findings.size() - kFindingsInText) + " more in findings";
        size_t fixable = 0;
        for (const lc::Finding& finding : result.findings) fixable += finding.fixable() ? 1 : 0;
        std::string next = fixNext;
        if (next.empty() && fixable > 0) {
            next = "check_level {fix: [\"all\"]} previews " + std::to_string(fixable) + " fix(es) (add output: true to apply as one undo step)";
            if (const lc::Finding* worst = result.worst(); worst && !worst->fixable()) next += "; " + worst->id + " needs a person: " + worst->fix;
            next += ".";
        } else if (next.empty()) {
            if (const lc::Finding* worst = result.worst()) next = "Fix " + worst->id + " first: " + worst->fix + ". Then call check_level again.";
        }
        if (!next.empty()) {
            data["next"] = next;
            text += "\n" + next;
        }
        // R126: the command line exits non-zero on a FAIL verdict
        if (result.verdict == lc::Status::Fail) data["cli_exit"] = 1;
        call->reply(ToolResult::success(text, data));
    }

}

void addCheckLevelHint(Json& result, SceneProject* sceneProject, Entity edited) {
    if (!sceneProject || !sceneProject->scene || edited == NULL_ENTITY) return;
    const Entity target = levelcheck::checkScopeOf(sceneProject->scene, edited);
    const std::string hint = "Check the level: check_level {\"scene\": " + std::to_string(sceneProject->id) + ", \"entity\": \"" +
                             McpRefs::entityPath(sceneProject, target) + "\"} (fix: [\"all\"] fixes what it can).";
    const std::string before = result.contains("next") && result["next"].is_string() ? result["next"].get<std::string>() : std::string();
    // a call with both a values op and a place op asks for the same check once
    if (before.find(hint) != std::string::npos) return;
    result["next"] = before.empty() ? hint : before + " " + hint;
}

} // namespace levelchecktools

void registerLevelCheckTools(McpRegistry& registry) {
    using namespace schema;
    ToolDef tool;
    tool.name = "check_level";
    tool.title = "Check Level";
    tool.description =
        "Scene Check of a scene or entity (Level World, Level, Grid); only: visible or selection. References, missing assets, "
        "stacked duplicates, zero scale, tilemap rules; empty_objects, reachable when listed. fix [ids, rules, all] previews; "
        "output:true applies (one undo step). "
        "jasper://docs/tilemaps.";
    tool.inputSchema = object({
        {"scene", sceneRef()},
        {"entity", entityRef()},
        {"only", withDefault(stringEnum("", {"scene", "visible", "selection"}), "scene")},
        {"rules", array(stringEnum("", levelcheck::ruleIds()), "")},
        {"epsilon", number("")},
        {"fix", array(string(""), "")},
        {"output", boolean("")},
        {"movement", object({
            {"mode", stringEnum("", {"platformer", "top_down"})},
            {"jump_height", integer("")},
            {"jump_distance", integer("")}
        })},
        {"start", entityRef()},
        {"targets", entities()}
    });
    tool.annotations.destructive = true;
    tool.allowedWhilePlaying = true;
    tool.activity = ToolActivity::Read;
    tool.handler = levelchecktools::checkLevelTool;
    registry.addTool(std::move(tool));
}

}
