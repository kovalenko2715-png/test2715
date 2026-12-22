// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

#include "mcp/tools/TilemapObjectOps.h"

#include "Project.h"
#include "command/CommandHandle.h"
#include "command/CommandHistory.h"
#include "command/type/CreateEntityCmd.h"
#include "component/GridComponent.h"
#include "component/ObjectLayerComponent.h"
#include "component/ScriptComponent.h"
#include "component/TilemapLayerComponent.h"
#include "level/LevelQueries.h"
#include "dataasset/DataAssets.h"
#include "mcp/McpRefs.h"
#include "mcp/McpValues.h"
#include "mcp/tools/LevelCheckTools.h"
#include "util/Prefab.h"
#include "util/Util.h"

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <map>
#include <sstream>

namespace jasperengine::editor::mcp::tilemapobjects {

// file-local, in a namespace of its own: a unity build merges the MCP tool sources
namespace {

namespace fs = std::filesystem;
namespace op = jasperengine::editor::objectplacement;

constexpr const char* kDefaultLayer = "Objects";
constexpr size_t kDefaultObjectLimit = 200;

Problem makeProblem(const std::string& kind, const std::string& field, const std::string& message, const std::string& fix) {
    Problem p;
    p.kind = kind;
    p.field = field;
    p.message = message;
    p.fix = fix;
    return p;
}

bool hasKey(const Json& object, const char* key) {
    return object.is_object() && object.contains(key) && !object[key].is_null();
}

bool cellOf(const Json& value, CellCoord& out) {
    if (!value.is_array() || value.size() != 2 || !value[0].is_number_integer() || !value[1].is_number_integer()) return false;
    out = CellCoord{value[0].get<int32_t>(), value[1].get<int32_t>()};
    return true;
}

// the lines of a grid (a string or lines); blank leading and trailing lines are no rows
bool linesOf(const Json& grid, std::vector<std::string>& lines) {
    if (grid.is_string()) {
        std::stringstream stream(grid.get<std::string>());
        std::string line;
        while (std::getline(stream, line)) {
            if (!line.empty() && line.back() == '\r') line.pop_back();
            lines.push_back(line);
        }
        while (!lines.empty() && lines.front().find_first_not_of(' ') == std::string::npos) lines.erase(lines.begin());
        while (!lines.empty() && lines.back().find_first_not_of(' ') == std::string::npos) lines.pop_back();
        return true;
    }
    if (grid.is_array()) {
        for (const Json& line : grid) lines.push_back(line.is_string() ? line.get<std::string>() : std::string());
        return true;
    }
    return false;
}

// the Grid of a GameObject: itself or the nearest one above it
Entity gridOf(Scene* scene, Entity entity) {
    for (Entity at = entity; at != NULL_ENTITY && scene->isEntityCreated(at);) {
        if (scene->findComponent<GridComponent>(at)) return at;
        at = levels::parentOf(scene, at);
    }
    return NULL_ENTITY;
}

void rollBack(CommandHistory* history, size_t mark) {
    while (history->position() > mark && history->canUndo() && history->undo()) {}
    history->freeRedo();
}

// a script property's value as get_entity shows it: references as the GameObject's id, name and path
Json valueJson(Project* project, SceneProject* sceneProject, const ScriptProperty& property) {
    if (property.type == ScriptPropertyType::EntityReference) {
        const EntityReference* reference = std::get_if<EntityReference>(&property.value);
        return reference ? McpValues::entityReferenceToJson(project, sceneProject, *reference) : Json(nullptr);
    }
    if (property.type == ScriptPropertyType::List && property.elementType == ScriptPropertyType::EntityReference) {
        Json list = Json::array();
        if (const ScriptPropertyList* items = std::get_if<ScriptPropertyList>(&property.value)) {
            for (const ScriptPropertyElement& item : items->items) {
                const EntityReference* reference = std::get_if<EntityReference>(&item);
                list.push_back(reference ? McpValues::entityReferenceToJson(project, sceneProject, *reference) : Json(nullptr));
            }
        }
        return list;
    }
    return DataAssets::toJson(project, property, property.value);
}

}  // namespace

bool PlaceOps::add(const Json& opJson, const std::string& where, Problem& error) {
    std::string layerName;
    if (hasKey(opJson, "layer")) {
        if (!opJson["layer"].is_string() || opJson["layer"].get<std::string>().empty()) {
            error = makeProblem("not_object_layer", where + ".layer", "layer is the name of the Object Layer under the Grid",
                                "give a name (a new one makes the layer)");
            return false;
        }
        layerName = opJson["layer"].get<std::string>();
    }
    CellCoord at{0, 0};
    if (hasKey(opJson, "at") && !cellOf(opJson["at"], at)) {
        error = makeProblem("invalid_value", where + ".at", "at must be a cell [x, y]", "pass integer cell coordinates, not world positions");
        return false;
    }
    const bool hasGrid = hasKey(opJson, "grid");
    const bool hasPrefab = hasKey(opJson, "prefab");
    if (hasGrid == hasPrefab) {
        error = makeProblem("invalid_value", where, "place takes grid and legend, or one prefab", "pass grid + legend (letters to prefabs) and at, or prefab and at (a cell)");
        return false;
    }

    // one entry: {prefab, name, values} at a cell
    const auto addItem = [&](const std::string& field, const Json& prefabJson, const Json& nameJson, const Json& values, CellCoord cell) {
        if (!prefabJson.is_string()) {
            error = makeProblem("unknown_prefab", field + ".prefab", "a prefab is a project-relative .prefab path", "give the path (list_prefabs lists them)");
            return false;
        }
        const std::string text = prefabJson.get<std::string>();
        fs::path absolute;
        std::string why;
        if (text.empty() || !McpRefs::resolveProjectPath(project, text, absolute, why, true) || !Util::isPrefabFile(text)) {
            error = makeProblem("unknown_prefab", field + ".prefab", "no prefab at \"" + text + "\"", "give a project-relative .prefab path (list_prefabs lists them)");
            return false;
        }
        const fs::path relative = project->getPrefabAssetPath(project->normalizeToProjectRelative(absolute).lexically_normal());
        Prefab* asset = project->loadPrefabAsset(relative);
        if (!asset || !asset->registry) {
            error = makeProblem("unknown_prefab", field + ".prefab", "the prefab \"" + text + "\" could not be read", "fix the prefab file, or place another prefab");
            return false;
        }
        if (!nameJson.is_null() && !nameJson.is_string()) {
            error = makeProblem("invalid_value", field + ".name", "name is a string", "give the object's name, which other values may name");
            return false;
        }
        if (!values.is_null() && !values.is_object()) {
            error = makeProblem("invalid_value", field + ".values", "values is an object {property: value}", "pass the script properties to set by name");
            return false;
        }
        if (values.is_object()) {
            const ScriptComponent* scripts = asset->root != NULL_ENTITY ? asset->registry->findComponent<ScriptComponent>(asset->root) : nullptr;
            for (auto it = values.begin(); it != values.end(); ++it) {
                bool found = false;
                std::string names;
                if (scripts) {
                    for (const ScriptEntry& entry : scripts->scripts) {
                        for (const ScriptProperty& property : entry.properties) {
                            found = found || property.name == it.key();
                            names += (names.empty() ? "" : ", ") + property.name;
                        }
                    }
                }
                if (!found) {
                    error = makeProblem("unknown_property", field + ".values." + it.key(),
                                        relative.stem().string() + " has no script property \"" + it.key() + "\"",
                                        names.empty() ? "its scripts declare no properties: drop values" : "use one of: " + names);
                    return false;
                }
            }
        }
        Item item;
        item.place.prefab = relative;
        item.place.cell = cell;
        item.place.name = nameJson.is_string() ? nameJson.get<std::string>() : std::string();
        item.place.values = values.is_object() ? values : Json::object();
        item.layerName = layerName;
        item.where = field;
        item.layerWhere = where + ".layer";
        items.push_back(std::move(item));
        return true;
    };

    if (hasPrefab) {
        return addItem(where, opJson["prefab"], hasKey(opJson, "name") ? opJson["name"] : Json(nullptr),
                       hasKey(opJson, "values") ? opJson["values"] : Json(nullptr), at);
    }

    std::vector<std::string> lines;
    if (!linesOf(opJson["grid"], lines)) {
        error = makeProblem("invalid_value", where + ".grid", "grid is a multi-line string or an array of lines", "add grid and legend");
        return false;
    }
    if (!hasKey(opJson, "legend") || !opJson["legend"].is_object()) {
        error = makeProblem("invalid_value", where + ".legend", "place with a grid needs legend {letter: prefab path or {prefab, name, values}}", "add legend");
        return false;
    }
    const Json& legend = opJson["legend"];
    std::map<char, size_t> uses;
    for (const std::string& line : lines) {
        for (char ch : line) uses[ch]++;
    }
    for (auto it = legend.begin(); it != legend.end(); ++it) {
        if (it.key().size() != 1) {
            error = makeProblem("invalid_value", where + ".legend", "legend keys are single characters, not \"" + it.key() + "\"", "use one letter per prefab");
            return false;
        }
        // a named entry is one object: two cells of it would make two objects of one name
        if (it.value().is_object() && hasKey(it.value(), "name") && uses[it.key()[0]] > 1) {
            error = makeProblem("invalid_value", where + ".legend['" + it.key() + "']",
                                "'" + it.key() + "' names one object but the grid has it " + std::to_string(uses[it.key()[0]]) + " times",
                                "give each named object a letter of its own");
            return false;
        }
    }
    const int rows = static_cast<int>(lines.size());
    // reading order: the top line first, each from the left (the order a chain links them in)
    for (int i = 0; i < rows; i++) {
        const int32_t y = at.y + (rows - 1 - i);
        for (size_t j = 0; j < lines[(size_t)i].size(); j++) {
            const char ch = lines[(size_t)i][j];
            if (ch == '.' || ch == ' ') continue;
            const std::string key(1, ch);
            if (!legend.contains(key)) {
                error = makeProblem("invalid_value", where + ".legend", std::string("character '") + ch + "' (line " + std::to_string(i + 1) + ") is not in the legend",
                                    "add it to legend; '.' and ' ' are empty cells");
                return false;
            }
            const Json& entry = legend[key];
            const CellCoord cell{at.x + static_cast<int32_t>(j), y};
            const std::string field = where + ".legend['" + key + "']";
            const bool ok = entry.is_object()
                ? addItem(field, hasKey(entry, "prefab") ? entry["prefab"] : Json(nullptr), hasKey(entry, "name") ? entry["name"] : Json(nullptr),
                          hasKey(entry, "values") ? entry["values"] : Json(nullptr), cell)
                : addItem(field, entry, Json(nullptr), Json(nullptr), cell);
            if (!ok) return false;
        }
    }
    return true;
}

bool PlaceOps::resolveLayer(Item& item, Entity grid, Problem& error) const {
    Scene* scene = sceneProject->scene;
    if (item.layerName.empty()) {
        // the Grid's first Object Layer, else a new one named Objects
        item.layerName = kDefaultLayer;
        for (Entity entity : sceneProject->entities) {
            if (levels::parentOf(scene, entity) == grid && scene->findComponent<ObjectLayerComponent>(entity)) {
                item.layerName = scene->getEntityName(entity);
                break;
            }
        }
    }
    Entity other = NULL_ENTITY;
    item.place.layer = op::findObjectLayer(sceneProject, grid, item.layerName, &other);
    item.place.grid = grid;
    if (item.place.layer == NULL_ENTITY && other != NULL_ENTITY) {
        const bool tiles = scene->findComponent<TilemapLayerComponent>(other) != nullptr;
        error = makeProblem("not_object_layer", item.layerWhere, "\"" + item.layerName + "\" is " + (tiles ? "a Tilemap Layer" : "a GameObject") + ", not an Object Layer",
                            tiles ? "place on an Object Layer: give layer a new name (it is made) or an Object Layer's" : "give layer a new name (it is made) or an Object Layer's");
        return false;
    }
    return true;
}

op::PlaceRequest PlaceOps::request() const {
    op::PlaceRequest request;
    for (const Item& item : items) request.items.push_back(item.place);
    return request;
}

Problem PlaceOps::located(const Problem& error) const {
    Problem out = error;
    // "items[3].values.door" -> "ops[1].legend['S'].values.door"
    if (error.field.rfind("items[", 0) == 0) {
        const size_t close = error.field.find(']');
        if (close != std::string::npos) {
            const size_t index = static_cast<size_t>(std::stoul(error.field.substr(6, close - 6)));
            if (index < items.size()) {
                const std::string rest = error.field.substr(close + 1);
                out.field = rest == ".layer" ? items[index].layerWhere : items[index].where + rest;
            }
        }
    }
    return out;
}

bool PlaceOps::plan(Entity grid, Problem& error) {
    planned = op::PlaceResult();
    if (grid == NULL_ENTITY) {
        // the call makes the Grid: its layers are new too, and apply runs the checks on it
        for (size_t i = 0; i < items.size(); i++) planned.placed.push_back(op::PlacedObject{i, NULL_ENTITY, items[i].place.cell, false});
        return true;
    }
    for (Item& item : items) {
        if (!resolveLayer(item, grid, error)) return false;
    }
    planned = op::planPlace(project, sceneProject->id, request());
    if (!planned.ok()) {
        error = located(planned.error);
        return false;
    }
    return true;
}

bool PlaceOps::apply(Entity grid, size_t mark, Problem& error) {
    CommandHistory* history = CommandHandle::get(sceneProject->id);
    for (Item& item : items) {
        if (!resolveLayer(item, grid, error)) {
            rollBack(history, mark);
            return false;
        }
        if (item.place.layer != NULL_ENTITY) continue;
        // R119: the layer is made on first use
        auto* create = new CreateEntityCmd(project, sceneProject->id, item.layerName, EntityCreationType::OBJECT_LAYER, grid);
        if (!history->addCommandNoMerge(create)) {
            error = makeProblem("not_object_layer", item.layerWhere, "the Object Layer \"" + item.layerName + "\" could not be made", "check the Grid, then try again");
            rollBack(history, mark);
            return false;
        }
        item.place.layer = create->getEntity();
    }
    planned = op::applyPlace(project, sceneProject->id, request());
    if (!planned.ok()) {
        error = located(planned.error);
        rollBack(history, mark);
        return false;
    }
    applied = true;
    if (history->position() > mark) history->groupSince(mark);
    return true;
}

void PlaceOps::report(Json& result) const {
    Json list = Json::array();
    Scene* scene = sceneProject->scene;
    for (const op::PlacedObject& placed : planned.placed) {
        const Item& item = items[placed.item];
        Json object = {{"prefab", item.place.prefab.generic_string()},
                       {"cell", Json::array({placed.cell.x, placed.cell.y})},
                       {"layer", item.layerName.empty() ? std::string(kDefaultLayer) : item.layerName},
                       {"moved", placed.moved}};
        if (applied && placed.entity != NULL_ENTITY && scene->isEntityCreated(placed.entity)) {
            object["entity"] = McpRefs::entityJson(sceneProject, placed.entity);
            object["name"] = scene->getEntityName(placed.entity);
        } else if (!item.place.name.empty()) {
            object["name"] = item.place.name;
        }
        list.push_back(std::move(object));
    }
    result["objects"] = list;
    if (!result.contains("warnings") || !result["warnings"].is_array()) result["warnings"] = Json::array();
    for (const std::string& warning : planned.warnings) result["warnings"].push_back(warning);
    // R127: objects placed, so the level is due a check
    if (applied && !planned.placed.empty() && planned.placed[0].entity != NULL_ENTITY && scene->isEntityCreated(planned.placed[0].entity))
        levelchecktools::addCheckLevelHint(result, sceneProject, planned.placed[0].entity);
}

std::string PlaceOps::summary(bool preview) const {
    size_t moved = 0;
    for (const op::PlacedObject& placed : planned.placed) moved += placed.moved ? 1 : 0;
    std::string text = " " + std::to_string(planned.placed.size()) + " object(s) " + (preview ? "would be placed" : "placed");
    if (moved > 0) text += " (" + std::to_string(moved) + " moved by their limit)";
    return text + ".";
}

bool PlaceOps::replyAlone(const CallPtr& call, Entity grid, bool preview, Problem& error) {
    if (!preview && !apply(grid, CommandHandle::get(sceneProject->id)->mark(), error)) return false;
    Json result = {{"kind", "grid"},
                   {"grid", grid != NULL_ENTITY ? McpRefs::entityJson(sceneProject, grid) : Json{{"id", nullptr}}},
                   {"warnings", Json::array()},
                   {"preview", preview}};
    report(result);
    if (preview) result["next"] = "A preview: nothing was written. Call again without preview to apply it.";
    call->ok(std::string(preview ? "Preview only (nothing written)." : "One undo step.") + summary(preview), result);
    return true;
}

Json gridObjects(Project* project, SceneProject* sceneProject, Entity grid, size_t limit) {
    Json list = Json::array();
    if (!sceneProject || !sceneProject->scene || grid == NULL_ENTITY) return list;
    Scene* scene = sceneProject->scene;
    // hierarchy order: the same scene reads back the same list (R129)
    for (Entity layer : sceneProject->entities) {
        op::LayerInfo info;
        if (!scene->findComponent<ObjectLayerComponent>(layer) || !op::layerInfo(scene, layer, info) || info.grid != grid) continue;
        for (const op::PlacedObjectInfo& object : op::objectsOf(sceneProject, layer)) {
            if (list.size() >= limit) return list;
            Json values = Json::object();
            for (const op::ObjectValue& value : op::differingValues(project, sceneProject, object.entity)) {
                values[value.property] = valueJson(project, sceneProject, value.declared);
            }
            list.push_back({{"entity", McpRefs::entityJson(sceneProject, object.entity)},
                            {"name", scene->getEntityName(object.entity)},
                            {"prefab", object.prefab.empty() ? Json(nullptr) : Json(object.prefab.generic_string())},
                            {"layer", scene->getEntityName(layer)},
                            {"cell", Json::array({object.cell.x, object.cell.y})},
                            {"values", values}});
        }
    }
    return list;
}

bool replyGridWithoutLayers(const CallPtr& call, Project* project, SceneProject* sceneProject, Entity entity) {
    if (!sceneProject || !sceneProject->scene) return false;
    Scene* scene = sceneProject->scene;
    const Entity grid = gridOf(scene, entity);
    if (grid == NULL_ENTITY) return false;
    bool objectLayers = false;
    for (Entity other : sceneProject->entities) {
        if (scene->findComponent<TilemapLayerComponent>(other) && gridOf(scene, other) == grid) return false;
        op::LayerInfo info;
        objectLayers = objectLayers || (scene->findComponent<ObjectLayerComponent>(other) && op::layerInfo(scene, other, info) && info.grid == grid);
    }
    if (!objectLayers) return false;
    const Json& args = call->args();
    const TileGridSpec spec = gridSpecOf(scene->getComponent<GridComponent>(grid));
    static const char* const kLayoutNames[] = {"rectangle", "isometric", "isometric_staggered", "hexagon"};
    Json result = {{"grid", McpRefs::entityJson(sceneProject, grid)},
                   {"layout", kLayoutNames[static_cast<int>(spec.layout)]},
                   {"cell_size", Json::array({spec.cellWidth, spec.cellHeight})},
                   {"layers", Json::array()},
                   {"tiles", 0}};
    const size_t limit = hasKey(args, "limit") && args["limit"].is_number_integer() ? static_cast<size_t>(std::max(1, args["limit"].get<int>())) : kDefaultObjectLimit;
    const Json objects = gridObjects(project, sceneProject, grid, limit);
    if (hasKey(args, "include_tiles") && args["include_tiles"].is_boolean() && args["include_tiles"].get<bool>()) result["objects"] = objects;
    call->ok("Grid \"" + scene->getEntityName(grid) + "\": no Tilemap Layer, " + std::to_string(objects.size()) + " object(s) on its Object Layers.", result);
    return true;
}

}  // namespace jasperengine::editor::mcp::tilemapobjects
