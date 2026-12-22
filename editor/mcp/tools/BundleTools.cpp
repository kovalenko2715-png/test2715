// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// edit_bundle (docs/specs/content-bundles.md R44): the project's bundle definitions, each change
// one project undo step (EditBundleCmd, bundle/BundleEdits.h), refused with its fix when it would
// leave the bundle unable to export; and this user's Simulate Not Installed of a bundle (R40), which
// is no project edit.

#include "McpTools.h"

#include "mcp/McpCall.h"
#include "mcp/McpContext.h"
#include "mcp/McpRegistry.h"
#include "mcp/McpSchema.h"

#include "Project.h"
#include "asset/Guid.h"
#include "bundle/BundleDefinition.h"
#include "bundle/BundleEdits.h"
#include "bundle/BundlePlay.h"
#include "util/AssetDatabase.h"
#include "util/FileUtils.h"

#include <filesystem>
#include <memory>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace jasperengine::editor::mcp {

namespace {

namespace fs = std::filesystem;
using namespace schema;

// a scene named by path or GUID -> its GUID
bool bundleSceneGuid(Project* project, const std::string& text, std::string& guid, std::string& error) {
    Guid found;
    if (AssetDatabase::isGuid(text)) found = Guid::parse(text);
    else found = project->getAssetDatabase().getAssetGuid(project->normalizeToProjectRelative(FileUtils::pathFromUtf8(text)));
    const fs::path path = found.isNull() ? fs::path() : project->getAssetDatabase().getPath(found);
    if (path.empty() || path.extension() != ".scene") {
        error = "values.scenes: " + text + " is not a scene of the project (a project-relative path or a GUID; edit_build_scenes lists them)";
        return false;
    }
    guid = found.str();
    return true;
}

bool bundleStrings(const Json& value, const char* key, std::vector<std::string>& out, std::string& error) {
    out.clear();
    if (value.is_null()) return true;
    if (!value.is_array()) {
        error = std::string("values.") + key + " must be a list of strings";
        return false;
    }
    for (const Json& item : value) {
        if (!item.is_string()) {
            error = std::string("values.") + key + " must be a list of strings";
            return false;
        }
        out.push_back(item.get<std::string>());
    }
    return true;
}

// values{} into `bundle`
bool applyBundleValues(Project* project, const Json& values, BundleDefinition& bundle, std::string& error) {
    if (!values.is_object()) {
        error = "values must be an object";
        return false;
    }
    for (const auto& [key, value] : values.items()) {
        if (key == "scenes") {
            std::vector<std::string> texts;
            if (!bundleStrings(value, "scenes", texts, error)) return false;
            bundle.scenes.clear();
            for (const std::string& text : texts) {
                BundleScene scene;
                if (!bundleSceneGuid(project, text, scene.guid, error)) return false;
                bundle.scenes.push_back(std::move(scene));
            }
        } else if (key == "extra_paths") {
            if (!bundleStrings(value, "extra_paths", bundle.extraPaths, error)) return false;
        } else if (key == "include_in_build") {
            if (!value.is_boolean()) {
                error = "values.include_in_build must be true or false";
                return false;
            }
            bundle.includeInBuild = value.get<bool>();
        } else if (key == "data") {
            // a list, so the rows keep their order
            bundle.data.clear();
            const char* shape = "values.data must be a list of {key, value} strings (the rows in order; [] clears them)";
            if (value.is_null()) continue;
            if (!value.is_array()) {
                error = shape;
                return false;
            }
            for (const Json& row : value) {
                if (!row.is_object() || !row.contains("key") || !row["key"].is_string() || !row.contains("value") || !row["value"].is_string()) {
                    error = shape;
                    return false;
                }
                bundle.data.emplace_back(row["key"].get<std::string>(), row["value"].get<std::string>());
            }
        } else if (key == "key") {
            if (!value.is_string() || !bundles::parseKey(value.get<std::string>(), bundle.key)) {
                error = "values.key must be project (the project's content key) or own (a key of its own, which your server gives the game)";
                return false;
            }
        } else {
            error = "values has no key " + key + " (scenes, extra_paths, include_in_build, data, key)";
            return false;
        }
    }
    return true;
}

Json bundleValuesJson(const BundleRegistry& registry, const BundleDefinition& bundle) {
    Json scenes = Json::array();
    for (const BundleScene& scene : bundle.scenes) scenes.push_back({{"guid", Guid::parse(scene.guid).str()}, {"path", registry.scenePath(scene)}});
    Json data = Json::array();
    for (const auto& [key, value] : bundle.data) data.push_back({{"key", key}, {"value", value}});
    return {{"scenes", scenes},
            {"extra_paths", bundle.extraPaths},
            {"include_in_build", bundle.includeInBuild},
            {"data", data},
            {"key", bundles::keyName(bundle.key)}};
}

Json bundleFindingsJson(const std::vector<BundleFinding>& findings) {
    Json list = Json::array();
    for (const BundleFinding& finding : findings) list.push_back(finding.message);
    return list;
}

std::string bundleFindingsText(const std::vector<BundleFinding>& findings) {
    std::string text;
    for (const BundleFinding& finding : findings) text += (text.empty() ? "" : "; ") + finding.message;
    return text;
}

// base's scenes as paths
Json baseScenesJson(Project* project, const BundleRegistry& registry) {
    Json scenes = Json::array();
    for (const std::string& guid : registry.baseScenes()) {
        const fs::path path = project->getAssetDatabase().getPath(Guid::parse(guid));
        scenes.push_back({{"guid", guid}, {"path", FileUtils::pathToGenericUtf8(path)}});
    }
    return scenes;
}

void editBundleTool(const CallPtr& call) {
    Project* project = call->ctx().project();
    const Json& args = call->args();
    const fs::path projectPath = project->getProjectPath();
    const std::string action = args.value("action", "list");
    const bool dryRun = args.value("dry_run", false);
    const std::string name = args.value("name", "");
    // the files as they are now: an edit outside the editor counts
    bundles::touch();
    const BundleRegistry registry(*project);
    std::string error;

    const std::set<std::string> simulated = bundleplay::simulatedNotInstalled(projectPath);

    if (action == "list") {
        Json list = Json::array();
        list.push_back({{"name", BundleDefinition::BASE}, {"implicit", true}, {"scenes", baseScenesJson(project, registry)}, {"include_in_build", true}});
        for (const BundleEntry& entry : registry.entries()) {
            Json item = {{"name", entry.name}, {"readable", entry.readable}};
            if (entry.readable) {
                item["scenes"] = entry.definition.scenes.size();
                item["include_in_build"] = entry.definition.includeInBuild;
                item["key"] = bundles::keyName(entry.definition.key);
                item["simulate_not_installed"] = simulated.count(entry.name) != 0;
            } else {
                item["error"] = entry.error;
            }
            list.push_back(item);
        }
        const std::vector<BundleFinding> findings = registry.validate();
        call->ok(std::to_string(registry.entries().size()) + " bundle(s) besides base" +
                     (findings.empty() ? "." : "; " + std::to_string(findings.size()) + " finding(s): " + bundleFindingsText(findings) + "."),
                 Json{{"bundles", list}, {"findings", bundleFindingsJson(findings)}});
        return;
    }

    if (name.empty()) {
        call->fail(action + " needs name (edit_bundle action list names them).");
        return;
    }
    const BundleEntry* entry = name == BundleDefinition::BASE ? nullptr : bundles::find(registry.entries(), name);

    if (action == "get") {
        if (name == BundleDefinition::BASE) {
            call->ok("base: the start scene, the loading scene and every Scenes In Build scene no bundle names.",
                     Json{{"name", BundleDefinition::BASE}, {"implicit", true}, {"scenes", baseScenesJson(project, registry)}});
            return;
        }
        BundleDefinition probe;
        if (!entry || !entry->readable) {
            bundles::load(projectPath, name, probe, error);
            call->fail(error + ".");
            return;
        }
        const std::vector<BundleFinding> findings = registry.validate(entry->name);
        call->ok("Bundle '" + entry->name + "': " + std::to_string(entry->definition.scenes.size()) + " scene(s)" +
                     (findings.empty() ? "." : "; " + bundleFindingsText(findings) + "."),
                 Json{{"name", entry->name},
                      {"file", FileUtils::pathToGenericUtf8(project->normalizeToProjectRelative(entry->file))},
                      {"values", bundleValuesJson(registry, entry->definition)},
                      {"simulate_not_installed", simulated.count(entry->name) != 0},
                      {"findings", bundleFindingsJson(findings)}});
        return;
    }

    // R40: this user's toggle, no project edit (no undo step); with values, the edit goes on below
    std::string toggled;
    if (args.contains("simulate_not_installed")) {
        const Json& simulate = args["simulate_not_installed"];
        if (action != "set" || !simulate.is_boolean()) {
            call->fail("simulate_not_installed is true or false, with action set.");
            return;
        }
        if (name == BundleDefinition::BASE || !entry || !entry->readable) {
            call->fail(name == BundleDefinition::BASE ? std::string("base is always installed: Simulate Not Installed is for the other bundles.")
                                                      : "No bundle '" + name + "' (edit_bundle action list names them).");
            return;
        }
        const bool on = simulate.get<bool>();
        if (!dryRun) {
            const io::WriteResult written = bundleplay::setSimulatedNotInstalled(projectPath, entry->name, on);
            if (!written.ok()) {
                call->fail("Simulate Not Installed was not saved: " + written.message + ".");
                return;
            }
        }
        toggled = "Simulate Not Installed " + std::string(on ? "on" : "off") + " for '" + entry->name + "' (yours, not the project's)";
        if (!args.contains("values")) {
            Json data = {{"simulate_not_installed", on}};
            if (on)
                data["next"] = "in Play its scenes fail to load and its files do not open until the game mounts its .jbundle from "
                               "data://bundles/ (build_project bundle makes one)";
            call->ok(toggled + ".", data);
            return;
        }
    }

    std::unique_ptr<EditBundleCmd> step;
    std::string done;
    BundleDefinition edited;
    if (action == "create") {
        edited.name = name;
        if (!applyBundleValues(project, args.value("values", Json::object()), edited, error)) {
            call->fail(error + ".");
            return;
        }
        step = bundleedits::create(*project, edited, error);
        done = "Created bundle '" + name + "'";
    } else if (action == "set") {
        if (entry && entry->readable) edited = entry->definition;
        edited.name = entry ? entry->name : name;
        if (!applyBundleValues(project, args.value("values", Json::object()), edited, error)) {
            call->fail(error + ".");
            return;
        }
        step = bundleedits::set(*project, edited, "Edit Bundle '" + edited.name + "'", error);
        done = "Saved bundle '" + edited.name + "'";
    } else if (action == "duplicate" || action == "rename") {
        const std::string newName = args.value("new_name", "");
        step = action == "rename" ? bundleedits::rename(*project, name, newName, error) : bundleedits::duplicate(*project, name, newName, error);
        done = (action == "rename" ? "Renamed bundle '" : "Duplicated bundle '") + name + "' as '" + newName + "'" +
               (action == "duplicate" ? " (without its scenes: a scene belongs to one bundle)" : "");
        edited.name = newName;
    } else if (action == "delete") {
        step = bundleedits::remove(*project, name, error);
        done = "Deleted bundle '" + name + "' (its scenes go back to base; undo puts it back)";
    } else {
        call->fail("action must be list, get, create, duplicate, rename, delete or set.");
        return;
    }
    if (!step) {
        call->fail("Bundle '" + name + "' not saved: " + error + ".");
        return;
    }
    Json files = Json::array();
    for (const EditBundleCmd::FileChange& change : step->fileChanges())
        files.push_back(FileUtils::pathToGenericUtf8(project->normalizeToProjectRelative(change.path)));
    if (dryRun) {
        call->ok("The edit is valid (nothing written).", Json{{"dry_run", true}, {"files", files}});
        return;
    }
    if (!bundleedits::commit(*project, std::move(step), error)) {
        call->fail(error + ".");
        return;
    }
    Json data = {{"files_written", files}};
    if (action != "delete") {
        const BundleRegistry after(*project);
        if (const BundleEntry* saved = bundles::find(after.entries(), edited.name); saved && saved->readable) {
            const std::vector<BundleFinding> findings = after.validate(saved->name);
            data["values"] = bundleValuesJson(after, saved->definition);
            data["findings"] = bundleFindingsJson(findings);
            if (!findings.empty()) done += "; " + bundleFindingsText(findings);
            // what the bundle now holds is computed, not stored: where to read it, and how it ships
            data["next"] = "get_build_info {\"bundle\": \"" + saved->name + "\"} lists the files it holds and why, with its warnings; "
                           "build_project {\"bundle\": \"" + saved->name + "\"} exports it";
        }
    }
    if (!toggled.empty()) done += "; " + toggled;
    call->ok(done + ".", data);
}

} // namespace

void registerBundleTools(McpRegistry& registry) {
    const Json stringItem = Json{{"type", "string"}};
    ToolDef tool;
    tool.name = "edit_bundle";
    tool.title = "Edit Bundle";
    tool.description =
        "Content bundles (Build Settings > Bundles): a lowercase name, scenes of Scenes In Build, Extra Paths globs, Include In Build, "
        "Data rows, Key. base is implicit (the start and loading scenes and every scene no bundle names): never create it. Each change "
        "is one undo step; a refused edit names its fix. The build list itself: edit_build_scenes.";
    tool.inputSchema = object({
        {"action", stringEnum("", {"list", "get", "create", "duplicate", "rename", "delete", "set"})},
        {"name", string("")},
        {"new_name", string("")},
        {"values", object({
            {"scenes", array(stringItem, "Paths or GUIDs.")},
            {"extra_paths", array(stringItem, "")},
            {"include_in_build", boolean("")},
            {"data", array(object({{"key", string("")}, {"value", string("")}}, {"key", "value"}), "")},
            {"key", stringEnum("", {"project", "own"})}
        })},
        {"simulate_not_installed", boolean("With set: Play runs without it until the game mounts its file. Yours alone.")},
        {"dry_run", withDefault(boolean(""), false)}
    }, {"action"});
    tool.group = "shipping";
    tool.allowedWhilePlaying = false;
    tool.handler = editBundleTool;
    registry.addTool(std::move(tool));
}

}
