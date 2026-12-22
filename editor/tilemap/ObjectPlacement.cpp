// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

#include "tilemap/ObjectPlacement.h"

#include "Project.h"
#include "command/CommandHandle.h"
#include "command/CommandHistory.h"
#include "command/type/EntityNameCmd.h"
#include "command/type/ImportPrefabCmd.h"
#include "command/type/MoveEntityOrderCmd.h"
#include "command/type/MultiPropertyCmd.h"
#include "command/type/PrefabPlacementCmd.h"
#include "command/type/PropertyCmd.h"
#include "component/GridComponent.h"
#include "component/ObjectLayerComponent.h"
#include "component/PrefabComponent.h"
#include "component/ScriptComponent.h"
#include "level/LevelQueries.h"
#include "math/Matrix4.h"
#include "mcp/McpRefs.h"
#include "render/gizmo/FieldGizmos.h"
#include "mcp/McpValues.h"
#include "util/Prefab.h"
#include "util/Util.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <fstream>
#include <map>
#include <set>
#include <sstream>
#include <system_error>

using namespace jasperengine;
using namespace jasperengine::editor;

namespace jasperengine::editor::objectplacement {

namespace fs = std::filesystem;
using Json = nlohmann::json;
using mcp::McpRefs;
using mcp::McpValues;

// file-local, in a namespace of its own: unity builds merge the editor's sources, and a helper here
// is found before any of theirs
namespace placementdetail {

    PixelProblem problem(const std::string& kind, const std::string& field, const std::string& message, const std::string& fix) {
        PixelProblem p;
        p.kind = kind;
        p.field = field;
        p.message = message;
        p.fix = fix;
        return p;
    }

    fs::path relativeOf(Project* project, const fs::path& path) {
        if (path.empty()) return {};
        return path.is_absolute() ? project->normalizeToProjectRelative(path).lexically_normal() : path.lexically_normal();
    }

    // a prefab file's block, read again when its time or size changes, and on every call while the
    // file was young when last read: a write in the same tick of a coarse clock (NTFS's ~16 ms, FAT's
    // 2 s) keeps the time, and a changed value of the same width (maxPerLevel 0 to 1) the size
    struct FileBlock {
        fs::file_time_type time{};
        std::uintmax_t size = 0;
        bool read = false;
        bool settled = false;
        std::optional<PrefabPlacement> placement;
    };

    constexpr std::chrono::seconds kUnsettledAge{2};

    std::map<std::string, FileBlock>& fileBlocks() {
        static std::map<std::string, FileBlock> blocks;
        return blocks;
    }

    std::optional<PrefabPlacement> fileBlock(const fs::path& absolute) {
        std::error_code timeError, sizeError;
        const fs::file_time_type time = fs::last_write_time(absolute, timeError);
        const std::uintmax_t size = fs::file_size(absolute, sizeError);
        if (timeError || sizeError) return std::nullopt;
        FileBlock& entry = fileBlocks()[absolute.generic_string()];
        if (!entry.read || !entry.settled || entry.time != time || entry.size != size) {
            entry.time = time;
            entry.size = size;
            entry.read = true;
            // judged before the read: a write after it gets a later time once this one is that old
            entry.settled = fs::file_time_type::clock::now() - time > kUnsettledAge;
            entry.placement.reset();
            std::ifstream in(absolute, std::ios::binary);
            std::stringstream text;
            text << in.rdbuf();
            try {
                entry.placement = prefabplacement::fromFile(YAML::Load(text.str()));
            } catch (const std::exception&) {
                // a file that does not parse lists nothing: its own load reports why
            }
        }
        return entry.placement;
    }

    // the scripts of a prefab asset's root GameObject (null when it has none)
    const ScriptComponent* prefabScripts(Project* project, const fs::path& prefab) {
        Prefab* asset = project->loadPrefabAsset(prefab);
        if (!asset || !asset->registry || asset->root == NULL_ENTITY) return nullptr;
        return asset->registry->findComponent<ScriptComponent>(asset->root);
    }

    // the first script property named `name` of `scripts`: its script's index too
    const ScriptProperty* findProperty(const ScriptComponent* scripts, const std::string& name, size_t* index = nullptr) {
        if (!scripts) return nullptr;
        for (size_t i = 0; i < scripts->scripts.size(); i++) {
            for (const ScriptProperty& property : scripts->scripts[i].properties) {
                if (property.name != name) continue;
                if (index) *index = i;
                return &property;
            }
        }
        return nullptr;
    }

    std::string propertyNames(const ScriptComponent* scripts) {
        std::string names;
        if (scripts) {
            for (const ScriptEntry& entry : scripts->scripts) {
                for (const ScriptProperty& property : entry.properties) names += (names.empty() ? "" : ", ") + property.name;
            }
        }
        return names;
    }

    bool isReference(const ScriptProperty& property) {
        return property.type == ScriptPropertyType::EntityReference ||
               (property.type == ScriptPropertyType::List && property.elementType == ScriptPropertyType::EntityReference);
    }

    bool isPoint(ScriptPropertyType type) {
        return type == ScriptPropertyType::Vector2 || type == ScriptPropertyType::Vector3;
    }

    bool cellOf(const Json& value, CellCoord& out) {
        if (!value.is_array() || value.size() != 2 || !value[0].is_number_integer() || !value[1].is_number_integer()) return false;
        out = CellCoord{value[0].get<int32_t>(), value[1].get<int32_t>()};
        return true;
    }

    // R120's shapes: {"cell": [x, y]} on a vec2 / vec3 property, {"cells": [...]} on a list of them
    bool cellsValue(const ScriptProperty& property, const Json& value, std::vector<CellCoord>& cells, bool& single) {
        if (!value.is_object()) return false;
        if (isPoint(property.type) && value.size() == 1 && value.contains("cell")) {
            CellCoord cell;
            if (!cellOf(value["cell"], cell)) return false;
            cells = {cell};
            single = true;
            return true;
        }
        if (property.type == ScriptPropertyType::List && isPoint(property.elementType) && value.size() == 1 && value.contains("cells") &&
            value["cells"].is_array()) {
            for (const Json& item : value["cells"]) {
                CellCoord cell;
                if (!cellOf(item, cell)) return false;
                cells.push_back(cell);
            }
            single = false;
            return true;
        }
        return false;
    }

    bool wantsCells(const ScriptProperty& property, const Json& value) {
        return value.is_object() && (value.contains("cell") || value.contains("cells")) &&
               (isPoint(property.type) || (property.type == ScriptPropertyType::List && isPoint(property.elementType)));
    }

    std::string stemOf(const fs::path& prefab) {
        return prefab.stem().string();
    }

    // the PrefabComponent of an instance root, resolved to the asset's project-relative path
    fs::path instancePrefab(Project* project, Scene* scene, Entity entity) {
        const PrefabComponent* component = scene->findComponent<PrefabComponent>(entity);
        if (!component) return {};
        const fs::path resolved = project->resolvePrefabPath(component->guid, component->path);
        return relativeOf(project, resolved.empty() ? fs::path(component->path) : resolved);
    }

    void rollBack(CommandHistory* history, size_t mark) {
        while (history->position() > mark && history->canUndo() && history->undo()) {}
        history->freeRedo();
    }

}

// ---- the placement block

std::optional<PrefabPlacement> ownPlacementOf(Project* project, const fs::path& prefab) {
    if (!project || prefab.empty()) return std::nullopt;
    // the file is the truth: setPlacement writes it at once (memory and file alike), and a block an
    // agent or another tool writes there is seen before the asset reloads
    return placementdetail::fileBlock(project->getProjectPath() / placementdetail::relativeOf(project, prefab));
}

std::optional<PrefabPlacement> placementOf(Project* project, const fs::path& prefab) {
    if (!project || prefab.empty()) return std::nullopt;
    fs::path current = placementdetail::relativeOf(project, prefab);
    std::set<fs::path> seen;
    // R49: a variant without a block uses its base's, the nearest one that has one
    while (!current.empty() && seen.insert(current).second) {
        if (std::optional<PrefabPlacement> own = ownPlacementOf(project, current)) return own;
        current = placementdetail::relativeOf(project, project->getPrefabFileBase(current));
    }
    return std::nullopt;
}

bool setPlacement(Project* project, const fs::path& prefab, std::optional<PrefabPlacement> placement,
                  const std::string& stepName, std::string& error) {
    const fs::path relative = project ? placementdetail::relativeOf(project, prefab) : fs::path();
    if (relative.empty() || !project->loadPrefabAsset(relative)) {
        error = "the prefab " + relative.generic_string() + " could not be read";
        return false;
    }
    if (ownPlacementOf(project, relative) == placement) return true;
    if (!project->getProjectCommandHistory()->addCommandNoMerge(new PrefabPlacementCmd(project, relative, std::move(placement), stepName))) {
        error = "the prefab " + relative.generic_string() + " could not be written";
        return false;
    }
    return true;
}

const std::vector<Vector4>& placementColors() {
    // twelve hues apart, light enough to read over dark and light art
    static const std::vector<Vector4> colors = {
        {0.90f, 0.30f, 0.30f, 1.0f}, {0.95f, 0.55f, 0.20f, 1.0f}, {0.95f, 0.80f, 0.25f, 1.0f}, {0.60f, 0.85f, 0.25f, 1.0f},
        {0.30f, 0.75f, 0.35f, 1.0f}, {0.25f, 0.75f, 0.65f, 1.0f}, {0.30f, 0.70f, 0.90f, 1.0f}, {0.36f, 0.50f, 0.95f, 1.0f},
        {0.55f, 0.40f, 0.90f, 1.0f}, {0.80f, 0.40f, 0.85f, 1.0f}, {0.90f, 0.40f, 0.60f, 1.0f}, {0.65f, 0.65f, 0.65f, 1.0f},
    };
    return colors;
}

PrefabPlacement defaultPlacement(const fs::path& prefab) {
    // FNV-1a of the file name: the same on every platform and run
    uint32_t hash = 2166136261u;
    for (unsigned char c : prefab.filename().generic_string()) {
        hash ^= c;
        hash *= 16777619u;
    }
    PrefabPlacement placement;
    placement.color = placementColors()[hash % placementColors().size()];
    return placement;
}

std::vector<fs::path> placeablePrefabs(Project* project) {
    std::vector<fs::path> out;
    if (!project) return out;
    for (const fs::path& file : project->findPrefabFiles()) {
        const fs::path relative = placementdetail::relativeOf(project, file);
        if (placementOf(project, relative)) out.push_back(relative);
    }
    std::sort(out.begin(), out.end());
    out.erase(std::unique(out.begin(), out.end()), out.end());
    return out;
}

// ---- an Object Layer and its Grid's cells

bool layerInfo(Scene* scene, Entity layer, LayerInfo& out) {
    if (!scene || layer == NULL_ENTITY || !scene->isEntityCreated(layer)) return false;
    const ObjectLayerComponent* component = scene->findComponent<ObjectLayerComponent>(layer);
    if (!component) return false;
    Entity grid = NULL_ENTITY;
    for (Entity at = layer; at != NULL_ENTITY;) {
        if (scene->findComponent<GridComponent>(at)) {
            grid = at;
            break;
        }
        at = levels::parentOf(scene, at);
    }
    if (grid == NULL_ENTITY) return false;
    out.scene = scene;
    out.layer = layer;
    out.grid = grid;
    out.spec = gridSpecOf(scene->getComponent<GridComponent>(grid));
    out.snap = component->snap;
    return true;
}

ObjectSnap snapOf(Project* project, const fs::path& prefab, ObjectSnap layerSnap) {
    const std::optional<PrefabPlacement> block = placementOf(project, prefab);
    return block && block->snap ? *block->snap : layerSnap;
}

TilePoint snapPoint(const TileGridSpec& spec, ObjectSnap snap, CellCoord cell, const std::optional<TilePoint>& dropped) {
    switch (snap) {
        case ObjectSnap::CellCenter:
            return tilegrid::cellCenter(spec, cell);
        case ObjectSnap::CellBottom: {
            const TilePoint center = tilegrid::cellCenter(spec, cell);
            TilePoint min, max;
            tilegrid::cellBounds(spec, cell, min, max);
            return TilePoint{center.x, min.y};
        }
        case ObjectSnap::CellCorner:
            return tilegrid::cellToLocal(spec, cell);
        case ObjectSnap::None:
            return dropped ? *dropped : tilegrid::cellCenter(spec, cell);
    }
    return tilegrid::cellCenter(spec, cell);
}

Vector3 planeToPosition(const TileGridSpec& spec, TilePoint point, const Vector3& keep) {
    float local[3] = {0.0f, 0.0f, 0.0f};
    tilegrid::planeToLocal(spec, point, local);
    Vector3 position(local[0], local[1], local[2]);
    if (spec.plane == TileGridPlane::XZ) position.y = keep.y;
    else position.z = keep.z;
    return position;
}

TilePoint positionToPlane(const TileGridSpec& spec, const Vector3& position) {
    const float local[3] = {position.x, position.y, position.z};
    return tilegrid::localToPlane(spec, local);
}

CellCoord cellOfPosition(const TileGridSpec& spec, const Vector3& position) {
    TilePoint point = positionToPlane(spec, position);
    // a Cell Bottom point lies on the cell's bottom edge, a Cell Corner one on its anchor: a step up
    // (along +v only, which leaves the diamond's and the hexagon's bottom vertex inside the cell)
    // keeps a float position that rounded a hair low in its own cell
    point.y += std::max(spec.cellHeight, 1e-6) * 1e-3;
    return tilegrid::localToCell(spec, point);
}

bool rayToCell(Scene* scene, const LayerInfo& info, const Ray& ray, TilePoint& point, CellCoord& cell) {
    if (!levels::hasTransform(scene, info.layer)) return false;
    const Matrix4 inverse = levels::worldMatrixOf(scene, info.layer).inverse();
    const Vector3 origin = inverse * ray.getOrigin();
    const Vector3 end = inverse * (ray.getOrigin() + ray.getDirection());
    const Vector3 direction = end - origin;
    const bool xz = info.spec.plane == TileGridPlane::XZ;
    const float planeValue = xz ? origin.y : origin.z;
    const float delta = xz ? direction.y : direction.z;
    if (std::fabs(delta) < 1e-9f) return false;
    const float t = -planeValue / delta;
    if (t < 0.0f) return false;
    const float local[3] = {origin.x + direction.x * t, origin.y + direction.y * t, origin.z + direction.z * t};
    point = tilegrid::localToPlane(info.spec, local);
    cell = tilegrid::localToCell(info.spec, point);
    return true;
}

// ---- what an Object Layer holds

std::vector<PlacedObjectInfo> objectsOf(SceneProject* sceneProject, Entity layer) {
    std::vector<PlacedObjectInfo> out;
    if (!sceneProject || !sceneProject->scene) return out;
    Scene* scene = sceneProject->scene;
    LayerInfo info;
    if (!layerInfo(scene, layer, info)) return out;
    for (Entity entity : sceneProject->entities) {
        if (levels::parentOf(scene, entity) != layer) continue;
        PlacedObjectInfo object;
        object.entity = entity;
        if (const PrefabComponent* component = scene->findComponent<PrefabComponent>(entity)) object.prefab = fs::path(component->path).lexically_normal();
        object.cell = cellOfPosition(info.spec, levels::localPositionOf(scene, entity));
        out.push_back(std::move(object));
    }
    return out;
}

std::vector<Entity> objectsAt(SceneProject* sceneProject, Entity layer, CellCoord cell) {
    std::vector<Entity> out;
    const std::vector<PlacedObjectInfo> objects = objectsOf(sceneProject, layer);
    for (auto it = objects.rbegin(); it != objects.rend(); ++it) {
        if (it->cell == cell) out.push_back(it->entity);
    }
    return out;
}

std::vector<ObjectValue> differingValues(Project* project, SceneProject* sceneProject, Entity object) {
    std::vector<ObjectValue> out;
    if (!project || !sceneProject || !sceneProject->scene) return out;
    Scene* scene = sceneProject->scene;
    const ScriptComponent* own = scene->findComponent<ScriptComponent>(object);
    const fs::path prefab = placementdetail::instancePrefab(project, scene, object);
    if (!own || prefab.empty()) return out;
    Prefab* asset = project->loadPrefabAsset(prefab);
    const ScriptComponent* source = asset && asset->registry && asset->root != NULL_ENTITY ? asset->registry->findComponent<ScriptComponent>(asset->root) : nullptr;
    const uint32_t instanceId = asset ? asset->getInstanceId(sceneProject->id, object) : 0;
    // a reference the prefab holds to one of its own GameObjects is that GameObject of the instance
    const auto local = [&](EntityReference reference) {
        if (asset && reference.entity != NULL_ENTITY && reference.sceneId == 0) {
            const Entity mapped = asset->getLocalEntity(sceneProject->id, instanceId, reference.entity);
            if (mapped != NULL_ENTITY) reference.entity = mapped;
        }
        return reference;
    };
    const auto localValue = [&](ScriptPropertyValue value) {
        if (EntityReference* reference = std::get_if<EntityReference>(&value)) {
            *reference = local(*reference);
        } else if (ScriptPropertyList* list = std::get_if<ScriptPropertyList>(&value)) {
            for (ScriptPropertyElement& item : list->items) {
                if (EntityReference* element = std::get_if<EntityReference>(&item)) *element = local(*element);
            }
        }
        return value;
    };
    std::map<std::string, size_t> seenClasses;
    for (const ScriptEntry& entry : own->scripts) {
        const size_t occurrence = seenClasses[entry.className]++;
        const ScriptEntry* sourceEntry = nullptr;
        if (source) {
            size_t count = 0;
            for (const ScriptEntry& candidate : source->scripts) {
                if (candidate.className == entry.className && count++ == occurrence) {
                    sourceEntry = &candidate;
                    break;
                }
            }
        }
        for (const ScriptProperty& property : entry.properties) {
            const ScriptProperty* sourceProperty = nullptr;
            if (sourceEntry) {
                for (const ScriptProperty& candidate : sourceEntry->properties) {
                    if (candidate.name == property.name) sourceProperty = &candidate;
                }
            }
            if (sourceProperty && localValue(sourceProperty->value) == property.value) continue;
            out.push_back(ObjectValue{property.name, property});
        }
    }
    return out;
}

// ---- limits

std::vector<Entity> limitScope(Project* project, SceneProject* sceneProject, Entity layerOrGrid, const fs::path& prefab) {
    std::vector<Entity> out;
    if (!project || !sceneProject || !sceneProject->scene) return out;
    Scene* scene = sceneProject->scene;
    const fs::path relative = placementdetail::relativeOf(project, prefab);
    const std::string guid = project->getPrefabGuid(relative);
    // R51 (R66): the Level holding the layer, or none: the scene's objects outside every Level
    const Entity level = levels::levelOf(scene, layerOrGrid);
    for (Entity entity : sceneProject->entities) {
        const PrefabComponent* component = scene->findComponent<PrefabComponent>(entity);
        if (!component) continue;
        const bool same = !guid.empty() && !component->guid.empty() ? component->guid == guid : fs::path(component->path).lexically_normal() == relative;
        if (same && levels::levelOf(scene, entity) == level) out.push_back(entity);
    }
    return out;
}

// ---- the place operation

Entity findObjectLayer(SceneProject* sceneProject, Entity grid, const std::string& name, Entity* other) {
    if (other) *other = NULL_ENTITY;
    if (!sceneProject || !sceneProject->scene) return NULL_ENTITY;
    Scene* scene = sceneProject->scene;
    for (Entity entity : sceneProject->entities) {
        if (levels::parentOf(scene, entity) != grid || scene->getEntityName(entity) != name) continue;
        if (scene->findComponent<ObjectLayerComponent>(entity)) return entity;
        if (other && *other == NULL_ENTITY) *other = entity;
    }
    return NULL_ENTITY;
}

PlaceResult planPlace(Project* project, uint32_t sceneId, const PlaceRequest& request) {
    PlaceResult result;
    SceneProject* sceneProject = project ? project->getScene(sceneId) : nullptr;
    if (!sceneProject || !sceneProject->scene) {
        result.error = placementdetail::problem("invalid_value", "scene", "the scene is not loaded", "open the scene first");
        return result;
    }
    Scene* scene = sceneProject->scene;
    std::map<std::string, size_t> names;
    for (size_t i = 0; i < request.items.size(); i++) {
        const std::string& name = request.items[i].name;
        if (name.empty()) continue;
        if (names.count(name)) {
            result.error = placementdetail::problem("invalid_value", "items[" + std::to_string(i) + "].name", "the name \"" + name + "\" is given to two objects of the call",
                                   "give each named object its own name");
            return result;
        }
        names[name] = i;
    }
    // R51 Prevent: the instances each (prefab, Level) has, and the ones this request adds
    std::map<std::pair<std::string, Entity>, size_t> counts;
    std::set<std::string> chainWarned;
    for (size_t i = 0; i < request.items.size(); i++) {
        const PlaceItem& item = request.items[i];
        const std::string where = "items[" + std::to_string(i) + "]";
        Entity scopeEntity = item.layer;
        if (item.layer != NULL_ENTITY) {
            LayerInfo info;
            if (!layerInfo(scene, item.layer, info)) {
                const std::string name = scene->isEntityCreated(item.layer) ? scene->getEntityName(item.layer) : std::to_string(item.layer);
                result.error = placementdetail::problem("not_object_layer", where + ".layer", "\"" + name + "\" is no Object Layer under a Grid",
                                       "name an Object Layer of the Grid, or a new name (the place op makes it)");
                return result;
            }
        } else if (item.grid == NULL_ENTITY || !scene->isEntityCreated(item.grid) || !scene->findComponent<GridComponent>(item.grid)) {
            result.error = placementdetail::problem("not_object_layer", where + ".layer", "no Object Layer and no Grid to make one under", "target a Grid or an Object Layer");
            return result;
        } else {
            scopeEntity = item.grid;
        }

        const fs::path relative = placementdetail::relativeOf(project, item.prefab);
        std::error_code exists;
        if (relative.empty() || !Util::isPrefabFile(relative.string()) || !fs::exists(project->getProjectPath() / relative, exists)) {
            result.error = placementdetail::problem("unknown_prefab", where + ".prefab", "no prefab at \"" + item.prefab.generic_string() + "\"",
                                   "give a project-relative .prefab path (list_prefabs lists them)");
            return result;
        }
        if (!project->loadPrefabAsset(relative)) {
            result.error = placementdetail::problem("unknown_prefab", where + ".prefab", "the prefab \"" + relative.generic_string() + "\" could not be read",
                                   "fix the prefab file (get_load_report says what it lacks), or place another prefab");
            return result;
        }

        const ScriptComponent* scripts = placementdetail::prefabScripts(project, relative);
        if (!item.values.is_null() && !item.values.is_object()) {
            result.error = placementdetail::problem("invalid_value", where + ".values", "values is an object {property: value}", "pass the script properties to set by name");
            return result;
        }
        if (item.values.is_object()) {
            for (auto it = item.values.begin(); it != item.values.end(); ++it) {
                const std::string field = where + ".values." + it.key();
                const ScriptProperty* property = placementdetail::findProperty(scripts, it.key());
                if (!property) {
                    const std::string listing = placementdetail::propertyNames(scripts);
                    result.error = placementdetail::problem("unknown_property", field, placementdetail::stemOf(relative) + " has no script property \"" + it.key() + "\"",
                                           listing.empty() ? "the prefab's scripts declare no properties: drop values" : "use one of: " + listing);
                    return result;
                }
                if (placementdetail::isReference(*property)) {
                    const Json list = it.value().is_array() ? it.value() : Json::array({it.value()});
                    for (const Json& target : list) {
                        if (!target.is_string()) continue;
                        const std::string text = target.get<std::string>();
                        if (text.empty() || names.count(text)) continue;
                        std::string why;
                        if (McpRefs::resolveEntity(sceneProject, Json{{"path", text}}, why) == NULL_ENTITY) {
                            result.error = placementdetail::problem("unresolved_reference", field,
                                                   "\"" + text + "\" names no object placed in this call and no GameObject of the scene",
                                                   "name an object of this call (its legend `name`), or give a GameObject's path from the scene root");
                            return result;
                        }
                    }
                } else if (placementdetail::wantsCells(*property, it.value())) {
                    std::vector<CellCoord> cells;
                    bool single = false;
                    if (!placementdetail::cellsValue(*property, it.value(), cells, single)) {
                        result.error = placementdetail::problem("invalid_value", field, "a cell value is {\"cell\": [x, y]} on a vec2 or vec3, {\"cells\": [[x, y], ...]} on a list of them",
                                               "give integer cell coordinates");
                        return result;
                    }
                }
            }
        }

        const std::optional<PrefabPlacement> block = request.exact ? std::nullopt : placementOf(project, relative);
        bool moved = false;
        if (block && block->maxPerLevel > 0) {
            const std::pair<std::string, Entity> key{relative.generic_string(), levels::levelOf(scene, scopeEntity)};
            auto count = counts.find(key);
            if (count == counts.end()) count = counts.emplace(key, limitScope(project, sceneProject, scopeEntity, relative).size()).first;
            if (count->second >= static_cast<size_t>(block->maxPerLevel)) {
                if (block->limit == PlacementLimit::Prevent) {
                    const std::string scope = key.second != NULL_ENTITY ? "the Level \"" + scene->getEntityName(key.second) + "\"" : std::string("the scene");
                    result.error = placementdetail::problem("limit_reached", where + ".prefab",
                                           placementdetail::stemOf(relative) + " allows " + std::to_string(block->maxPerLevel) + " per Level and " + scope + " has " +
                                               std::to_string(count->second),
                                           "delete or move the one placed already, or set the prefab's placement limit to Move Existing");
                    return result;
                }
                moved = true;
            } else {
                count->second++;
            }
        }
        if (block && !block->chain.empty() && !chainWarned.count(relative.generic_string())) {
            const ScriptProperty* chained = placementdetail::findProperty(scripts, block->chain);
            if (!chained || chained->type != ScriptPropertyType::EntityReference) {
                chainWarned.insert(relative.generic_string());
                result.warnings.push_back("placement.chain of " + placementdetail::stemOf(relative) + " names \"" + block->chain +
                                          "\", which is no GameObject reference property of its scripts: nothing is chained");
            }
        }
        result.placed.push_back(PlacedObject{i, NULL_ENTITY, item.cell, moved});
    }
    return result;
}

PlaceResult applyPlace(Project* project, uint32_t sceneId, const PlaceRequest& request) {
    PlaceResult result = planPlace(project, sceneId, request);
    if (!result.ok()) return result;
    result.placed.clear();
    SceneProject* sceneProject = project->getScene(sceneId);
    Scene* scene = sceneProject->scene;
    CommandHistory* history = CommandHandle::get(sceneId);
    const auto fail = [&](const std::string& kind, const std::string& field, const std::string& message, const std::string& fix) {
        result.error = placementdetail::problem(kind, field, message, fix);
        result.placed.clear();
        return result;
    };

    std::vector<Entity> entities(request.items.size(), NULL_ENTITY);
    std::map<std::string, Entity> named;
    for (size_t i = 0; i < request.items.size(); i++) {
        const PlaceItem& item = request.items[i];
        const std::string where = "items[" + std::to_string(i) + "]";
        LayerInfo info;
        if (!layerInfo(scene, item.layer, info)) {
            return fail("not_object_layer", where + ".layer", "the item has no Object Layer to go under", "make the Object Layer first");
        }
        const fs::path relative = placementdetail::relativeOf(project, item.prefab);
        const TilePoint point = request.exact && item.dropped ? *item.dropped : snapPoint(info.spec, snapOf(project, relative, info.snap), item.cell, item.dropped);
        const std::optional<PrefabPlacement> block = request.exact ? std::nullopt : placementOf(project, relative);
        Entity entity = NULL_ENTITY;
        bool moved = false;
        if (block && block->maxPerLevel > 0 && block->limit == PlacementLimit::MoveExisting) {
            const std::vector<Entity> scope = limitScope(project, sceneProject, item.layer, relative);
            if (scope.size() >= static_cast<size_t>(block->maxPerLevel)) {
                // R51 Move Existing: the oldest instance of its scope goes to the new cell
                entity = scope.front();
                moved = true;
            }
        }
        if (moved) {
            if (levels::hasTransform(scene, entity) && levels::parentOf(scene, entity) != item.layer &&
                !history->addCommandNoMerge(new MoveEntityOrderCmd(project, sceneId, entity, item.layer, InsertionType::INTO))) {
                return fail("limit_reached", where + ".prefab", "the existing " + scene->getEntityName(entity) + " could not be moved under the Object Layer",
                            "unpack or move it by hand, or set the prefab's placement limit to Prevent");
            }
            const Vector3 current = levels::localPositionOf(scene, entity);
            const Vector3 position = planeToPosition(info.spec, point, current);
            if (position != current) {
                history->addCommandNoMerge(new PropertyCmd<Vector3>(project, sceneId, entity, ComponentType::Transform, "position", position));
            }
            if (!item.name.empty() && scene->getEntityName(entity) != item.name) {
                history->addCommandNoMerge(new EntityNameCmd(project, sceneId, entity, item.name));
            }
        } else {
            Prefab* asset = project->loadPrefabAsset(relative);
            const Vector3 keep = asset && asset->registry ? levels::localPositionOf(asset->registry.get(), asset->root) : Vector3(0.0f, 0.0f, 0.0f);
            auto* create = new ImportPrefabCmd(project, sceneId, relative, item.layer, true);
            create->setQuiet(true);
            create->setDropPosition(planeToPosition(info.spec, point, keep), false);
            if (!item.name.empty()) create->setRootName(item.name);
            if (!history->addCommandNoMerge(create)) {
                return fail("unknown_prefab", where + ".prefab", "the prefab \"" + relative.generic_string() + "\" could not be instantiated here",
                            "check that it can go into this scene (a prefab cannot hold itself)");
            }
            entity = create->getRootEntity();
        }
        entities[i] = entity;
        if (!item.name.empty()) named[item.name] = entity;
        result.placed.push_back(PlacedObject{i, entity, item.cell, moved});
    }

    // a reference by name: an object of this request, else a GameObject's path
    const auto referenceJson = [&](const Json& value) -> Json {
        if (!value.is_string()) return value;
        const std::string text = value.get<std::string>();
        if (text.empty()) return nullptr;
        if (auto it = named.find(text); it != named.end()) return Json{{"id", it->second}};
        std::string why;
        const Entity target = McpRefs::resolveEntity(sceneProject, Json{{"path", text}}, why);
        return target != NULL_ENTITY ? Json{{"id", target}} : value;
    };
    // R46, R120: a cell's centre relative to the object, as the field gizmos read it: an offset from
    // the object's world position (FieldGizmos' convention: rotation and scale do not apply), a vec2
    // in the nearest Grid's plane
    const auto pointJson = [&](const LayerInfo& info, Entity entity, ScriptPropertyType type, CellCoord cell) -> Json {
        const Matrix4 model = levels::worldMatrixOf(scene, info.layer);
        const Vector3 at = levels::localPositionOf(scene, entity);
        const Vector3 centre = planeToPosition(info.spec, tilegrid::cellCenter(info.spec, cell), at);
        const ScriptPropertyElement element = FieldGizmos::worldToPoint(model * at, FieldGizmos::planeOf(FieldGizmos::nearestGrid(scene, entity)),
                                                                         type == ScriptPropertyType::Vector3, model * centre);
        if (const Vector3* point = std::get_if<Vector3>(&element)) return Json::array({point->x, point->y, point->z});
        if (const Vector2* point = std::get_if<Vector2>(&element)) return Json::array({point->x, point->y});
        return nullptr;
    };
    const auto setValues = [&](Entity entity, const std::vector<McpValues::Change>& changes, const std::string& field) {
        auto* multi = new MultiPropertyCmd();
        std::string error;
        if (!McpValues::appendChangeCommands(project, sceneProject, {entity}, changes, *multi, error)) {
            delete multi;
            result.error = placementdetail::problem("invalid_value", field, error, "give each property a value of its type (get_entity lists them)");
            return false;
        }
        if (multi->empty()) {
            delete multi;
            return true;
        }
        if (!history->addCommandNoMerge(multi)) {
            result.error = placementdetail::problem("invalid_value", field, "the values could not be set", "give each property a value of its type (get_entity lists them)");
            return false;
        }
        return true;
    };

    for (size_t i = 0; i < request.items.size(); i++) {
        const PlaceItem& item = request.items[i];
        if (!item.values.is_object() || item.values.empty()) continue;
        const std::string where = "items[" + std::to_string(i) + "].values";
        LayerInfo info;
        layerInfo(scene, item.layer, info);
        const ScriptComponent* scripts = scene->findComponent<ScriptComponent>(entities[i]);
        std::vector<McpValues::Change> changes;
        for (auto it = item.values.begin(); it != item.values.end(); ++it) {
            size_t index = 0;
            const ScriptProperty* property = placementdetail::findProperty(scripts, it.key(), &index);
            if (!property) {
                return fail("unknown_property", where + "." + it.key(), scene->getEntityName(entities[i]) + " has no script property \"" + it.key() + "\"",
                            "use one of: " + placementdetail::propertyNames(scripts));
            }
            Json value = it.value();
            if (placementdetail::isReference(*property)) {
                if (value.is_array()) {
                    for (Json& element : value) element = referenceJson(element);
                } else {
                    value = referenceJson(value);
                }
            } else if (placementdetail::wantsCells(*property, value)) {
                std::vector<CellCoord> cells;
                bool single = false;
                placementdetail::cellsValue(*property, value, cells, single);
                if (single) {
                    value = pointJson(info, entities[i], property->type, cells.front());
                } else {
                    value = Json::array();
                    for (const CellCoord& cell : cells) value.push_back(pointJson(info, entities[i], property->elementType, cell));
                }
            }
            McpValues::Change change;
            change.component = ComponentType::ScriptComponent;
            change.property = "scripts[" + std::to_string(index) + "]." + it.key();
            change.value = value;
            changes.push_back(std::move(change));
        }
        if (!setValues(entities[i], changes, where)) {
            result.placed.clear();
            return result;
        }
    }

    // R52: each new instance of a chained prefab goes on its chain property of the one placed before
    std::map<std::string, std::pair<Entity, int>> previous;   // prefab -> (instance, its item; -1: the session's)
    if (request.chainFrom != NULL_ENTITY && scene->isEntityCreated(request.chainFrom)) {
        const fs::path prefab = placementdetail::instancePrefab(project, scene, request.chainFrom);
        if (!prefab.empty()) previous[prefab.generic_string()] = {request.chainFrom, -1};
    }
    for (size_t i = 0; i < request.items.size() && !request.exact; i++) {
        const fs::path relative = placementdetail::relativeOf(project, request.items[i].prefab);
        const std::optional<PrefabPlacement> block = placementOf(project, relative);
        if (!block || block->chain.empty()) continue;
        const std::string key = relative.generic_string();
        auto it = previous.find(key);
        if (it != previous.end() && it->second.first != entities[i] && scene->isEntityCreated(it->second.first)) {
            const int item = it->second.second;
            const bool given = item >= 0 && request.items[(size_t)item].values.is_object() && request.items[(size_t)item].values.contains(block->chain);
            size_t index = 0;
            const ScriptProperty* chained = placementdetail::findProperty(scene->findComponent<ScriptComponent>(it->second.first), block->chain, &index);
            if (!given && chained && chained->type == ScriptPropertyType::EntityReference) {
                McpValues::Change change;
                change.component = ComponentType::ScriptComponent;
                change.property = "scripts[" + std::to_string(index) + "]." + block->chain;
                change.value = Json{{"id", entities[i]}};
                if (!setValues(it->second.first, {change}, "items[" + std::to_string(i) + "].prefab")) {
                    result.placed.clear();
                    return result;
                }
            }
        }
        previous[key] = {entities[i], static_cast<int>(i)};
    }
    return result;
}

PlaceResult place(Project* project, uint32_t sceneId, const PlaceRequest& request) {
    CommandHistory* history = CommandHandle::get(sceneId);
    const size_t mark = history->mark();
    PlaceResult result = applyPlace(project, sceneId, request);
    if (!result.ok()) {
        placementdetail::rollBack(history, mark);
        return result;
    }
    std::string name = request.undoName;
    if (name.empty()) {
        std::set<std::string> prefabs;
        for (const PlaceItem& item : request.items) prefabs.insert(placementdetail::stemOf(item.prefab));
        name = prefabs.size() == 1 ? "Place " + *prefabs.begin() : std::string("Place Objects");
    }
    if (history->position() > mark) history->groupSince(mark, name);
    return result;
}

}
