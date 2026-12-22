// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

#include "tilemap/LevelCheck.h"

#include "Project.h"
#include "Catalog.h"
#include "asset/MissingAssetTracker.h"
#include "util/EntityClipboard.h"
#include "yaml-cpp/yaml.h"
#include "component/GridComponent.h"
#include "component/LevelComponent.h"
#include "component/LevelWorldComponent.h"
#include "component/ObjectLayerComponent.h"
#include "component/PrefabComponent.h"
#include "component/ScriptComponent.h"
#include "component/TilemapCollider2DComponent.h"
#include "component/TilemapLayerComponent.h"
#include "component/Transform.h"
#include "command/CommandHandle.h"
#include "command/type/DeleteEntityCmd.h"
#include "command/type/MultiPropertyCmd.h"
#include "command/type/PropertyCmd.h"
#include "level/LevelQueries.h"
#include "math/AABB.h"
#include "math/Matrix4.h"
#include "math/Vector4.h"
#include "object/Camera.h"
#include "render/SceneRender.h"
#include "mcp/McpRefs.h"
#include "reflect/Reflect.h"
#include "subsystem/TilemapValues.h"
#include "subsystem/TransformPropagation.h"
#include "tilemap/ObjectPlacement.h"
#include "tilemap/TileGridLayout.h"
#include "tilemap/TileRuleSolver.h"
#include "tilemap/TileRulesPool.h"
#include "tilemap/TilesetPool.h"
#include "util/ScriptFieldInfo.h"
#include "preset/Preset.h"
#include "util/FileUtils.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <deque>
#include <filesystem>
#include <functional>
#include <map>
#include <span>
#include <unordered_map>
#include <unordered_set>

using namespace jasperengine;
using namespace jasperengine::editor;

namespace jasperengine::editor::levelcheck {

// file-local, in a namespace of its own: unity builds merge the editor's sources
namespace levelcheckdetail {

    namespace fs = std::filesystem;
    namespace op = jasperengine::editor::objectplacement;

    // cells read per rule before giving up on a region (R79's region limit)
    constexpr int64_t kRegionCells = MAX_TILE_REGION_CELLS;
    // coverage cells collected before the painted overrides are taken out
    constexpr size_t kCoverageCells = 100000;

    pixelart::PixelProblem problem(const std::string& kind, const std::string& field, const std::string& message, const std::string& fix) {
        pixelart::PixelProblem p;
        p.kind = kind;
        p.field = field;
        p.message = message;
        p.fix = fix;
        return p;
    }

    std::string cellText(CellCoord cell) {
        return "(" + std::to_string(cell.x) + ", " + std::to_string(cell.y) + ")";
    }

    std::string cellsText(const std::vector<CellCoord>& cells, size_t shown) {
        std::string text;
        for (size_t i = 0; i < cells.size() && i < shown; i++) text += (i ? ", " : "") + cellText(cells[i]);
        if (cells.size() > shown) text += ", ...";
        return text;
    }

    std::string lowered(std::string text) {
        for (char& c : text) c = (char)std::tolower((unsigned char)c);
        return text;
    }

    Status worse(Status a, Status b) {
        return (int)a > (int)b ? a : b;
    }

    // what the rules read about one scene
    struct Ctx {
        Project* project = nullptr;
        SceneProject* sceneProject = nullptr;
        Scene* scene = nullptr;
        const Options* options = nullptr;
        std::vector<Entity> order;                       // the scene's GameObjects, hierarchy order
        std::unordered_map<Entity, std::string> paths;
        std::unordered_set<Entity> inScope;
        Entity scope = NULL_ENTITY;
        ScopeKind scopeKind = ScopeKind::Scene;
        std::vector<Finding> findings;

        std::string path(Entity entity) const {
            auto it = paths.find(entity);
            if (it != paths.end()) return it->second;
            return "GameObject " + std::to_string(entity);
        }
        std::string name(Entity entity) const {
            return scene->isEntityCreated(entity) ? scene->getEntityName(entity) : "GameObject " + std::to_string(entity);
        }
        // `"<path>"` for messages and fixes
        std::string quoted(Entity entity) const {
            return "\"" + path(entity) + "\"";
        }
        bool covers(Entity entity) const {
            return inScope.count(entity) != 0;
        }
        void add(Finding finding) {
            findings.push_back(std::move(finding));
        }
    };

    Entity parentOf(Scene* scene, Entity entity) {
        const Transform* transform = scene->findComponent<Transform>(entity);
        return transform ? transform->parent : NULL_ENTITY;
    }

    bool isUnder(Scene* scene, Entity entity, Entity root) {
        for (int guard = 0; entity != NULL_ENTITY && guard < 4096; guard++) {
            if (entity == root) return true;
            entity = parentOf(scene, entity);
        }
        return false;
    }

    // the nearest Grid on the GameObject or above it (TilemapSystem::findGrid's rule)
    Entity gridOf(Scene* scene, Entity entity) {
        for (int guard = 0; entity != NULL_ENTITY && guard < 4096; guard++) {
            if (scene->findComponent<GridComponent>(entity)) return entity;
            entity = parentOf(scene, entity);
        }
        return NULL_ENTITY;
    }

    TileGridSpec specOf(Scene* scene, Entity grid) {
        const GridComponent* component = scene->findComponent<GridComponent>(grid);
        return component ? gridSpecOf(*component) : TileGridSpec{};
    }

    // the Grid's cell at a world point; a point on a cell's bottom edge counts in that cell, as a
    // Cell Bottom object stands (objectplacement::cellOfPosition's step)
    bool cellAtWorld(Scene* scene, Entity grid, const Vector3& world, CellCoord& out) {
        const Transform* transform = scene->findComponent<Transform>(grid);
        if (!transform || !scene->findComponent<GridComponent>(grid)) return false;
        const TileGridSpec spec = specOf(scene, grid);
        const Vector3 local = transform->modelMatrix.inverse() * world;
        const float coordinates[3] = {local.x, local.y, local.z};
        TilePoint point = tilegrid::localToPlane(spec, coordinates);
        point.y += std::max(spec.cellHeight, 1e-6) * 1e-3;
        out = tilegrid::localToCell(spec, point);
        return true;
    }

    // a GameObject's cell on `grid`: a placed object's own cell (what get_tilemap reads back), else
    // the cell under its world position
    bool objectCell(Scene* scene, Entity object, Entity grid, CellCoord& out) {
        const Transform* transform = scene->findComponent<Transform>(object);
        if (!transform) return false;
        op::LayerInfo info;
        if (transform->parent != NULL_ENTITY && op::layerInfo(scene, transform->parent, info) && info.grid == grid) {
            out = op::cellOfPosition(info.spec, transform->position);
            return true;
        }
        return cellAtWorld(scene, grid, transform->worldPosition, out);
    }

    // ---- the layers and objects of the scope

    struct ValuesLayer {
        Entity entity = NULL_ENTITY;
        Entity grid = NULL_ENTITY;
        const TilemapLayerComponent* component = nullptr;
        TileValueTableRef table;
        TileLayerBounds bounds;
    };

    std::vector<ValuesLayer> valuesLayers(Ctx& c, const std::function<bool(Entity)>& accept) {
        std::vector<ValuesLayer> out;
        for (Entity entity : c.order) {
            const TilemapLayerComponent* layer = c.scene->findComponent<TilemapLayerComponent>(entity);
            if (!layer || !tilemapvalues::isValuesLayer(*layer) || !accept(entity)) continue;
            ValuesLayer values;
            values.entity = entity;
            values.grid = gridOf(c.scene, entity);
            values.component = layer;
            values.table = tilemapvalues::tableOf(*layer);
            values.bounds = tilemapvalues::layerBounds(c.scene, entity);
            out.push_back(std::move(values));
        }
        return out;
    }

    // the value a reader sees at a cell (0 outside the bounds: R4)
    int valueAt(const ValuesLayer& layer, CellCoord cell) {
        if (layer.bounds.bounded && !layer.bounds.cells.contains(cell)) return 0;
        return layer.component->cells.read().getTerrainValue(cell);
    }

    TileValueCollision collisionAt(const ValuesLayer& layer, CellCoord cell) {
        const int value = valueAt(layer, cell);
        if (value == 0 || !layer.table.known()) return TileValueCollision::None;
        const TileValueDef* def = layer.table.find(value);
        return def ? def->collision : TileValueCollision::None;
    }

    std::string valueName(const ValuesLayer& layer, int value) {
        const TileValueDef* def = layer.table.known() ? layer.table.find(value) : nullptr;
        return def ? def->name : "value " + std::to_string(value);
    }

    struct PlacedObject {
        Entity entity = NULL_ENTITY;
        Entity layer = NULL_ENTITY;
        Entity grid = NULL_ENTITY;
        CellCoord cell;
    };

    // the children of the Object Layers, in hierarchy order
    std::vector<PlacedObject> placedObjects(Ctx& c) {
        std::vector<PlacedObject> out;
        std::unordered_map<Entity, op::LayerInfo> layers;
        for (Entity entity : c.order) {
            op::LayerInfo info;
            if (c.scene->findComponent<ObjectLayerComponent>(entity) && op::layerInfo(c.scene, entity, info)) layers[entity] = info;
        }
        for (Entity entity : c.order) {
            const Entity parent = parentOf(c.scene, entity);
            auto it = layers.find(parent);
            if (it == layers.end()) continue;
            const Transform* transform = c.scene->findComponent<Transform>(entity);
            PlacedObject object;
            object.entity = entity;
            object.layer = parent;
            object.grid = it->second.grid;
            object.cell = op::cellOfPosition(it->second.spec, transform->position);
            out.push_back(object);
        }
        return out;
    }

    void sortCells(std::vector<CellCoord>& cells) {
        std::sort(cells.begin(), cells.end());
        cells.erase(std::unique(cells.begin(), cells.end()), cells.end());
    }

    void setCells(Finding& finding, Entity layer, std::vector<CellCoord> cells, size_t limit) {
        sortCells(cells);
        finding.layer = layer;
        finding.cellCount = cells.size();
        if (cells.size() > limit) cells.resize(limit);
        finding.cells = std::move(cells);
    }

    std::string setScriptFix(Ctx& c, Entity entity, const ScriptEntry& entry, const std::string& property, const std::string& value) {
        return "set_script_properties {\"entity\": " + c.quoted(entity) + ", \"script\": \"" + entry.className + "\", \"values\": {\"" +
               property + "\": " + value + "}}";
    }

    // ---- references and fields

    std::string propertyLabel(const ScriptEntry& entry, const std::string& property, int element) {
        std::string label = (entry.className.empty() ? std::string() : entry.className + ".") + property;
        if (element >= 0) label += "[" + std::to_string(element) + "]";
        return label;
    }

    void checkScripts(Ctx& c, bool references, bool fields) {
        const uint32_t sceneId = c.sceneProject->id;
        for (Entity entity : c.order) {
            if (!c.covers(entity)) continue;
            const ScriptComponent* scripts = c.scene->findComponent<ScriptComponent>(entity);
            if (!scripts) continue;
            for (size_t scriptIndex = 0; scriptIndex < scripts->scripts.size(); scriptIndex++) {
                const ScriptEntry& entry = scripts->scripts[scriptIndex];
                for (const ScriptProperty& property : entry.properties) {
                    for (const ScriptPropertyIssue& issue : ScriptFieldInfo::issues(c.project, entry, property)) {
                        const bool unset = issue.kind == ScriptPropertyIssueKind::RequiredUnset;
                        if ((unset && !references) || (!unset && !fields)) continue;
                        Finding finding;
                        finding.rule = unset ? "references" : "fields";
                        finding.kind = scriptPropertyIssueKindName(issue.kind);
                        finding.status = Status::Fail;
                        finding.entity = entity;
                        finding.property = propertyLabel(entry, issue.property, issue.element);
                        finding.id = finding.rule + "/" + finding.kind + "/" + c.path(entity) + "." + finding.property;
                        finding.message = c.name(entity) + ": " + issue.message;
                        finding.scriptIndex = (int)scriptIndex;
                        finding.scriptProperty = property.name;
                        finding.element = issue.element;
                        if (issue.kind == ScriptPropertyIssueKind::OutOfRange) finding.fixAction = "Clamp " + finding.property + " into its range";
                        if (unset) {
                            const bool reference = property.type == ScriptPropertyType::EntityReference ||
                                                   (property.type == ScriptPropertyType::List && property.elementType == ScriptPropertyType::EntityReference);
                            finding.fix = issue.fix + ": " +
                                          setScriptFix(c, entity, entry, property.name, reference ? "\"<path of the GameObject>\"" : "<value>");
                        } else {
                            finding.fix = issue.fix + ": " + setScriptFix(c, entity, entry, property.name, "<value>");
                        }
                        c.add(std::move(finding));
                    }
                    if (!references) continue;
                    // the stored references: one, or a list's
                    std::vector<std::pair<EntityReference, int>> stored;
                    if (property.type == ScriptPropertyType::EntityReference) {
                        if (const EntityReference* ref = std::get_if<EntityReference>(&property.value)) stored.emplace_back(*ref, -1);
                    } else if (property.type == ScriptPropertyType::List && property.elementType == ScriptPropertyType::EntityReference) {
                        if (const ScriptPropertyList* list = std::get_if<ScriptPropertyList>(&property.value)) {
                            for (size_t i = 0; i < list->items.size(); i++) {
                                if (const EntityReference* ref = std::get_if<EntityReference>(&list->items[i])) stored.emplace_back(*ref, (int)i);
                            }
                        }
                    }
                    for (const auto& [ref, element] : stored) {
                        if (ref.entity == NULL_ENTITY) continue;
                        const bool here = ref.sceneId == 0 || ref.sceneId == sceneId;
                        if (here && c.scene->isEntityCreated(ref.entity)) continue;
                        Finding finding;
                        finding.rule = "references";
                        finding.kind = here ? "destroyed_reference" : "other_scene_reference";
                        finding.status = here ? Status::Fail : Status::Warn;
                        finding.entity = entity;
                        finding.property = propertyLabel(entry, property.name, element);
                        finding.id = finding.rule + "/" + finding.kind + "/" + c.path(entity) + "." + finding.property;
                        finding.scriptIndex = (int)scriptIndex;
                        finding.scriptProperty = property.name;
                        finding.element = element;
                        if (here) {
                            finding.fixAction = "Clear " + finding.property;
                            finding.message = c.name(entity) + ": " + finding.property + " references GameObject " + std::to_string(ref.entity) +
                                              ", which no longer exists";
                            finding.fix = "point it at an existing GameObject, or clear it: " +
                                          setScriptFix(c, entity, entry, property.name, element >= 0 ? "[...]" : "\"<path of the GameObject>\"");
                        } else {
                            finding.message = c.name(entity) + ": " + finding.property + " references GameObject " + std::to_string(ref.entity) +
                                              " of scene " + std::to_string(ref.sceneId) + ", another scene: it resolves only while both are loaded";
                            finding.fix = "reference a GameObject of this scene, or keep it if the game loads both scenes together";
                        }
                        c.add(std::move(finding));
                    }
                }
            }
        }
    }

    // ---- bounds

    void checkBounds(Ctx& c, const std::vector<PlacedObject>& objects, const std::vector<ValuesLayer>& allValues) {
        const size_t limit = c.options->cellLimit;
        // objects outside their Level's rectangle, and objects in a solid cell
        for (const PlacedObject& object : objects) {
            if (!c.covers(object.entity)) continue;
            const Entity level = levels::levelOf(c.scene, object.entity);
            if (level != NULL_ENTITY && !levels::cellInside(c.scene, level, object.grid, object.cell)) {
                Finding finding;
                finding.rule = "bounds";
                finding.kind = "object_outside_level";
                finding.status = Status::Warn;
                finding.entity = object.entity;
                setCells(finding, object.grid, {object.cell}, limit);
                finding.id = "bounds/object_outside_level/" + c.path(object.entity);
                finding.message = c.name(object.entity) + " stands in cell " + cellText(object.cell) + ", outside its Level " + c.quoted(level) + "'s rectangle";
                finding.fix = "move it into the Level (edit_tilemap place at a cell inside it), or resize the Level to cover it";
                c.add(std::move(finding));
            }
            for (const ValuesLayer& layer : allValues) {
                if (layer.grid != object.grid || collisionAt(layer, object.cell) != TileValueCollision::Solid) continue;
                Finding finding;
                finding.rule = "bounds";
                finding.kind = "object_in_solid";
                finding.status = Status::Warn;
                finding.entity = object.entity;
                setCells(finding, layer.entity, {object.cell}, limit);
                finding.id = "bounds/object_in_solid/" + c.path(object.entity);
                finding.message = c.name(object.entity) + " stands in cell " + cellText(object.cell) + ", which holds the solid value " +
                                  valueName(layer, valueAt(layer, object.cell)) + " on " + c.quoted(layer.entity);
                finding.fix = "move it to an open cell (edit_tilemap place), or clear the value under it";
                c.add(std::move(finding));
                break;
            }
        }
        // values and tiles outside their Level's rectangle (kept, R59, but not read: R4)
        for (Entity entity : c.order) {
            if (!c.covers(entity)) continue;
            const TilemapLayerComponent* layer = c.scene->findComponent<TilemapLayerComponent>(entity);
            if (!layer) continue;
            const Entity level = levels::levelOf(c.scene, entity);
            if (level == NULL_ENTITY) continue;
            const bool values = tilemapvalues::isValuesLayer(*layer);
            CellRect inside;
            if (values) {
                const TileLayerBounds bounds = tilemapvalues::layerBounds(c.scene, entity);
                if (!bounds.bounded) continue;
                inside = bounds.cells;
            } else {
                const Entity grid = gridOf(c.scene, entity);
                if (grid == NULL_ENTITY) continue;
                inside = levels::cellRect(c.scene, level, grid);
            }
            std::vector<CellCoord> outside;
            layer->cells.read().forEachUsed([&](CellCoord cell, uint32_t value, uint8_t terrain) {
                const bool used = values ? terrain != 0 : !cellValueEmpty(value);
                if (used && !inside.contains(cell)) outside.push_back(cell);
            });
            if (outside.empty()) continue;
            Finding finding;
            finding.rule = "bounds";
            finding.kind = values ? "value_outside_level" : "tile_outside_level";
            finding.status = Status::Warn;
            finding.entity = entity;
            setCells(finding, entity, std::move(outside), limit);
            finding.id = "bounds/" + finding.kind + "/" + c.path(entity);
            finding.message = std::to_string(finding.cellCount) + (values ? " value(s)" : " tile(s)") + " of " + c.quoted(entity) +
                              " lie outside its Level " + c.quoted(level) + "'s rectangle: kept, but " +
                              (values ? "no rule, collider or NavGrid reads them" : "outside the level") + " (" + cellsText(finding.cells, 8) + ")";
            finding.fix = std::string("erase them (edit_tilemap ") + (values ? "values erase" : "erase") +
                          " on those cells), or resize the Level to cover them";
            c.add(std::move(finding));
        }
    }

    // ---- coverage

    void unavailable(Ctx& c, Entity entity, const std::string& why, const std::string& fix) {
        Finding finding;
        finding.rule = "coverage";
        finding.kind = "coverage_unavailable";
        finding.status = Status::Warn;
        finding.entity = entity;
        finding.id = "coverage/coverage_unavailable/" + c.path(entity);
        finding.message = "the coverage of the Rule layer " + c.quoted(entity) + " cannot be read: " + why;
        finding.fix = fix;
        c.add(std::move(finding));
    }

    void checkCoverage(Ctx& c) {
        const size_t limit = c.options->cellLimit;
        for (Entity entity : c.order) {
            if (!c.covers(entity)) continue;
            const TilemapLayerComponent* layer = c.scene->findComponent<TilemapLayerComponent>(entity);
            if (!layer || !tilemapvalues::isRuleLayer(*layer)) continue;
            const TilemapLayerComponent* source = layer->valueSource != NULL_ENTITY ? c.scene->findComponent<TilemapLayerComponent>(layer->valueSource) : nullptr;
            if (!source || !tilemapvalues::isValuesLayer(*source)) {
                unavailable(c, entity, "its Value Source is not a Values layer", "set its valueSource to the Values layer it draws (set_properties tilemaplayer.valueSource)");
                continue;
            }
            const std::shared_ptr<const TileRulesRuntime> rules = TileRulesPool::get(layer->tileRules);
            if (!rules || !rules->data) {
                unavailable(c, entity, "its Tile Rules " + layer->tileRules.path + " did not load", "fix or recreate the .tilerules (edit_tile_rules {path, check: true})");
                continue;
            }
            const int ruleIndex = rules->data->findLayer(layer->ruleLayer);
            if (ruleIndex < 0) {
                unavailable(c, entity, "\"" + layer->ruleLayer + "\" is not a rule layer of " + layer->tileRules.path,
                            "set ruleLayer to one of the asset's rule layers (edit_tile_rules {path, check: true} lists them)");
                continue;
            }
            const std::shared_ptr<const TilesetRuntime> tileset = layer->tileset.empty() ? nullptr : TilesetPool::get(layer->tileset.path);
            if (!tileset || !tileset->data) {
                unavailable(c, entity, layer->tileset.empty() ? std::string("it has no tileset") : "its tileset " + layer->tileset.path + " did not load",
                            "set its tileset (set_properties tilemaplayer.tileset)");
                continue;
            }
            const Entity grid = gridOf(c.scene, entity);
            const TileGridSpec spec = specOf(c.scene, grid);
            if (!tilerules::supportsLayout(spec.layout)) {
                unavailable(c, entity, "Tile Rules need a Rectangle or Isometric Grid", "use a Rectangle or Isometric Grid for Rule layers");
                continue;
            }
            const TileLayerBounds bounds = tilemapvalues::layerBounds(c.scene, layer->valueSource);
            tilerules::SolveContext context{*rules->data, ruleIndex, *tileset->data};
            context.seed = layer->seed;
            context.enabledGroups = std::span<const std::string>(layer->enabledGroups);
            context.bounds = bounds.cells;
            context.bounded = bounds.bounded;
            context.layout = spec.layout;
            context.opaque = std::span<const uint8_t>(tileset->opaque);
            const TileCells& values = source->cells.read();
            const CellRect region = tilerules::solveRegion(values, context);
            if (region.exceeds(kRegionCells)) {
                unavailable(c, entity, "its values span " + std::to_string(region.area()) + " cells, over the " + std::to_string(kRegionCells) +
                                           " a check reads", "check one Level at a time (entity)");
                continue;
            }
            const tilerules::Coverage coverage = region.isEmpty() ? tilerules::Coverage{} : tilerules::coverage(values, context, region, kCoverageCells);
            const TileCells& painted = layer->cells.read();
            const std::string ruleLayer = "\"" + layer->ruleLayer + "\" of " + layer->tileRules.path;
            for (const tilerules::CoverageValue& value : coverage.noTileForValue) {
                // R26: a tile painted on the Rule layer's cell is that cell's art
                std::vector<CellCoord> cells;
                for (const CellCoord& cell : value.cells) {
                    if (cellValueEmpty(painted.get(cell))) cells.push_back(cell);
                }
                const uint64_t uncounted = value.count > value.cells.size() ? value.count - value.cells.size() : 0;
                if (cells.empty() && uncounted == 0) continue;
                Finding finding;
                finding.rule = "coverage";
                finding.kind = "no_tile_for_value";
                finding.status = Status::Warn;
                finding.entity = entity;
                setCells(finding, entity, std::move(cells), limit);
                finding.cellCount += uncounted;
                finding.id = "coverage/no_tile_for_value/" + c.path(entity) + "/" + value.name;
                finding.message = std::to_string(finding.cellCount) + " cell(s) of " + value.name + " get no tile from the rule layer " + ruleLayer +
                                  " (" + cellsText(finding.cells, 8) + ")";
                finding.fix = "add a rule or a template for " + value.name + " to rule layer \"" + layer->ruleLayer + "\": edit_tile_rules {\"path\": \"" +
                              layer->tileRules.path + "\", \"check\": true} lists what is missing (tool_groups: tilemaps)";
                c.add(std::move(finding));
            }
            {
                const std::vector<int32_t> missing = tilerules::missingTiles(context);
                if (missing.empty()) continue;
                std::string ids;
                for (size_t i = 0; i < missing.size() && i < 16; i++) ids += (i ? ", " : "") + std::to_string(missing[i]);
                if (missing.size() > 16) ids += ", ...";
                Finding finding;
                finding.rule = "coverage";
                finding.kind = "missing_tile";
                finding.status = Status::Warn;
                finding.entity = entity;
                finding.id = "coverage/missing_tile/" + c.path(entity);
                finding.message = "the rules of " + ruleLayer + " name tile id(s) " + ids + " that " + layer->tileset.path + " lacks: they draw nothing";
                finding.fix = "add those tiles to the tileset (edit_tileset) or change the rules' tiles (edit_tile_rules; tool_groups: tilemaps)";
                c.add(std::move(finding));
            }
        }
    }

    // ---- collision

    void checkCollision(Ctx& c, const std::vector<ValuesLayer>& layers) {
        for (const ValuesLayer& layer : layers) {
            if (!c.covers(layer.entity) || !layer.table.known()) continue;
            std::string colliding;
            for (const TileValueDef& value : *layer.table.values) {
                if (value.collision == TileValueCollision::Solid || value.collision == TileValueCollision::OneWay)
                    colliding += (colliding.empty() ? "" : ", ") + value.name;
            }
            if (colliding.empty()) continue;
            const TilemapCollider2DComponent* collider = c.scene->findComponent<TilemapCollider2DComponent>(layer.entity);
            if (collider && collider->source == TileColliderSource::Values) continue;
            Finding finding;
            finding.rule = "collision";
            finding.kind = "no_values_collider";
            finding.status = Status::Fail;
            finding.entity = layer.entity;
            finding.id = "collision/no_values_collider/" + c.path(layer.entity);
            if (collider) {
                finding.message = "the Values layer " + c.quoted(layer.entity) + " has colliding values (" + colliding +
                                  ") but its Tilemap Collider 2D reads another source: nothing collides with them";
                finding.fix = "set_properties {\"entity\": " + c.quoted(layer.entity) + ", \"values\": {\"tilemapcollider2d\": {\"source\": \"values\"}}}";
            } else {
                finding.message = "the Values layer " + c.quoted(layer.entity) + " has colliding values (" + colliding +
                                  ") and no Tilemap Collider 2D with source Values: nothing collides with them";
                finding.fix = "add_component {\"entity\": " + c.quoted(layer.entity) + ", \"component\": [\"rigidbody2d\", \"tilemapcollider2d\"], " +
                              "\"values\": {\"rigidbody2d\": {\"type\": \"static\"}, \"tilemapcollider2d\": {\"source\": \"values\"}}}";
            }
            c.add(std::move(finding));
        }
    }

    // ---- seams

    // the Values layers under a Level, its first one reports the cells
    std::vector<const ValuesLayer*> levelValues(Ctx& c, const std::vector<ValuesLayer>& all, Entity level) {
        std::vector<const ValuesLayer*> out;
        for (const ValuesLayer& layer : all) {
            if (layer.grid != NULL_ENTITY && layer.table.known() && levels::levelOf(c.scene, layer.entity) == level) out.push_back(&layer);
        }
        return out;
    }

    // whether a world point is solid in any of the layers; `cell` is its cell in the first layer's Grid
    bool solidAt(Ctx& c, const std::vector<const ValuesLayer*>& layers, const Vector3& point, CellCoord& cell) {
        bool solid = false;
        for (size_t i = 0; i < layers.size(); i++) {
            CellCoord at;
            if (!cellAtWorld(c.scene, layers[i]->grid, point, at)) continue;
            if (i == 0) cell = at;
            if (collisionAt(*layers[i], at) == TileValueCollision::Solid) solid = true;
        }
        return solid;
    }

    void checkSeamPair(Ctx& c, const std::vector<ValuesLayer>& all, Entity a, Entity b, const levels::LevelBox& boxA,
                       const levels::LevelNeighbour& relation) {
        const std::vector<const ValuesLayer*> layersA = levelValues(c, all, a);
        const std::vector<const ValuesLayer*> layersB = levelValues(c, all, b);
        if (layersA.empty() && layersB.empty()) return;
        const auto cellSize = [&](const std::vector<const ValuesLayer*>& layers, bool alongX) {
            if (layers.empty()) return 0.0;
            const TileGridSpec spec = specOf(c.scene, layers[0]->grid);
            const Transform* transform = c.scene->findComponent<Transform>(layers[0]->grid);
            const double scale = transform ? std::fabs(alongX ? transform->worldScale.x : transform->worldScale.y) : 1.0;
            return std::max(1e-4, (alongX ? tilegrid::pitchX(spec) : tilegrid::pitchY(spec)) * (scale > 0.0 ? scale : 1.0));
        };
        const bool vertical = relation.side == levels::LevelSide::East || relation.side == levels::LevelSide::West;
        // the step along the edge, and half a cell across it on each side
        double step = cellSize(layersA.empty() ? layersB : layersA, !vertical);
        const double halfA = (layersA.empty() ? cellSize(layersB, vertical) : cellSize(layersA, vertical)) * 0.5;
        const double halfB = (layersB.empty() ? cellSize(layersA, vertical) : cellSize(layersB, vertical)) * 0.5;
        double edge = 0.0, sign = 1.0;
        switch (relation.side) {
            case levels::LevelSide::East: edge = boxA.right(); sign = 1.0; break;
            case levels::LevelSide::West: edge = boxA.x; sign = -1.0; break;
            case levels::LevelSide::North: edge = boxA.top(); sign = 1.0; break;
            case levels::LevelSide::South: edge = boxA.y; sign = -1.0; break;
            default: return;
        }
        const double from = relation.from, to = relation.to;
        if (to <= from || step <= 0.0) return;
        std::vector<CellCoord> cellsA, cellsB;
        const size_t steps = (size_t)std::min(100000.0, std::floor((to - from) / step + 1e-6));
        for (size_t k = 0; k < steps; k++) {
            const double along = from + (k + 0.5) * step;
            const Vector3 pointA = vertical ? Vector3((float)(edge - sign * halfA), (float)along, 0.0f)
                                            : Vector3((float)along, (float)(edge - sign * halfA), 0.0f);
            const Vector3 pointB = vertical ? Vector3((float)(edge + sign * halfB), (float)along, 0.0f)
                                            : Vector3((float)along, (float)(edge + sign * halfB), 0.0f);
            CellCoord cellA, cellB;
            const bool solidA = solidAt(c, layersA, pointA, cellA);
            const bool solidB = solidAt(c, layersB, pointB, cellB);
            if (solidA == solidB) continue;
            if (!layersA.empty()) cellsA.push_back(cellA);
            if (!layersB.empty()) cellsB.push_back(cellB);
        }
        if (cellsA.empty() && cellsB.empty()) return;
        const size_t limit = c.options->cellLimit;
        Finding finding;
        finding.rule = "seams";
        finding.kind = "seam_mismatch";
        finding.status = Status::Warn;
        finding.entity = a;
        const size_t count = std::max(cellsA.size(), cellsB.size());
        if (!layersA.empty()) setCells(finding, layersA[0]->entity, std::move(cellsA), limit);
        if (!layersB.empty()) {
            sortCells(cellsB);
            if (cellsB.size() > limit) cellsB.resize(limit);
            finding.otherLayer = layersB[0]->entity;
            finding.otherCells = std::move(cellsB);
        }
        finding.cellCount = count;
        finding.id = "seams/seam_mismatch/" + c.path(a) + "|" + c.path(b);
        finding.message = c.quoted(a) + " and its " + std::string(levels::sideName(relation.side)) + " neighbour " + c.quoted(b) + " disagree on solid at " +
                          std::to_string(count) + " cell(s) of their touching edge" +
                          (finding.cells.empty() ? std::string() : " (" + c.name(a) + ": " + cellsText(finding.cells, 8) + ")") +
                          (finding.otherCells.empty() ? std::string() : " (" + c.name(b) + ": " + cellsText(finding.otherCells, 8) + ")");
        finding.fix = "make the edge cells agree: give both sides the same solid value, or neither (edit_tilemap values on the listed cells)";
        c.add(std::move(finding));
    }

    void checkSeams(Ctx& c, const std::vector<ValuesLayer>& all) {
        // the Level Worlds whose Levels the scope touches
        std::vector<Entity> worlds;
        for (Entity entity : c.order) {
            if (!c.scene->findComponent<LevelWorldComponent>(entity)) continue;
            bool touched = c.covers(entity);
            if (!touched) {
                for (Entity level : levels::levelsOf(c.scene, entity)) touched = touched || c.covers(level);
            }
            if (touched) worlds.push_back(entity);
        }
        for (Entity world : worlds) {
            const std::vector<Entity> levelList = levels::levelsOf(c.scene, world);
            const std::vector<levels::LevelBox> boxes = levels::worldBoxes(c.scene, levelList);
            for (size_t i = 0; i < levelList.size(); i++) {
                for (const levels::LevelNeighbour& neighbour : levels::neighbours(boxes, i)) {
                    if (neighbour.index <= i) continue;
                    const levels::LevelSide side = neighbour.side;
                    if (side != levels::LevelSide::North && side != levels::LevelSide::East && side != levels::LevelSide::South && side != levels::LevelSide::West)
                        continue;
                    // a Level in scope with its neighbour (a Level's check sees its seams)
                    if (!c.covers(levelList[i]) && !c.covers(levelList[neighbour.index])) continue;
                    checkSeamPair(c, all, levelList[i], levelList[neighbour.index], boxes[i], neighbour);
                }
            }
        }
    }

    // ---- limits

    void checkLimits(Ctx& c) {
        struct Group {
            fs::path prefab;
            Entity level = NULL_ENTITY;
            std::vector<Entity> instances;
        };
        std::vector<Group> groups;
        std::map<std::pair<std::string, Entity>, size_t> index;
        for (Entity entity : c.order) {
            const PrefabComponent* component = c.scene->findComponent<PrefabComponent>(entity);
            if (!component) continue;
            fs::path prefab = c.project->resolvePrefabPath(component->guid, component->path);
            if (prefab.empty()) prefab = component->path;
            if (prefab.is_absolute()) prefab = c.project->normalizeToProjectRelative(prefab);
            prefab = prefab.lexically_normal();
            const std::string key = component->guid.empty() ? prefab.generic_string() : component->guid;
            const Entity level = levels::levelOf(c.scene, entity);
            auto [it, made] = index.emplace(std::make_pair(key, level), groups.size());
            if (made) groups.push_back(Group{prefab, level, {}});
            groups[it->second].instances.push_back(entity);
        }
        for (const Group& group : groups) {
            bool touched = false;
            for (Entity entity : group.instances) touched = touched || c.covers(entity);
            if (!touched || group.prefab.empty()) continue;
            const std::optional<PrefabPlacement> placement = op::placementOf(c.project, group.prefab);
            if (!placement || placement->maxPerLevel <= 0 || (int64_t)group.instances.size() <= (int64_t)placement->maxPerLevel) continue;
            const size_t max = (size_t)placement->maxPerLevel;
            std::string names;
            for (size_t i = 0; i < group.instances.size() && i < 8; i++) names += (i ? ", " : "") + c.path(group.instances[i]);
            if (group.instances.size() > 8) names += ", ...";
            Finding finding;
            finding.rule = "limits";
            finding.kind = "limit_exceeded";
            finding.status = Status::Fail;
            finding.entity = group.instances[max];
            const std::string where = group.level != NULL_ENTITY ? "the Level " + c.quoted(group.level) : std::string("the scene outside every Level");
            finding.id = "limits/limit_exceeded/" + group.prefab.generic_string() + "@" + (group.level != NULL_ENTITY ? c.path(group.level) : std::string("scene"));
            finding.message = std::to_string(group.instances.size()) + " instances of " + group.prefab.generic_string() + " in " + where +
                              ", over its maxPerLevel of " + std::to_string(max) + ": " + names;
            finding.fix = "delete " + std::to_string(group.instances.size() - max) + " of them (delete_entities), or raise maxPerLevel in " +
                          group.prefab.generic_string() + "'s placement block";
            c.add(std::move(finding));
        }
    }

    // ---- R4: the visible part and the selection

    // active in the hierarchy and inside the Scene view camera's frustum (bounds, else the
    // position); without a Scene view camera every active GameObject
    std::unordered_set<Entity> visibleEntities(SceneProject* sceneProject, const std::vector<Entity>& order) {
        std::unordered_set<Entity> out;
        Scene* scene = sceneProject->scene;
        SceneRender* render = sceneProject->sceneRender;
        Camera* camera = render ? render->getCamera() : nullptr;
        const Matrix4 viewProjection = camera ? camera->getViewProjectionMatrix() : Matrix4();
        for (Entity entity : order) {
            if (!scene->isEntityActiveInHierarchy(entity)) continue;
            if (!camera) {
                out.insert(entity);
                continue;
            }
            std::vector<Vector3> points;
            const AABB box = render->getEntitiesAABB({entity});
            if (!box.isNull() && !box.isInfinite()) {
                const Vector3* corners = box.getCorners();
                points.assign(corners, corners + 8);
            } else {
                points.push_back(scene->getComponent<Transform>(entity).worldPosition);
            }
            // outside when every point is beyond the same clip plane (conservative)
            unsigned beyondAll = 0x3f;
            for (const Vector3& point : points) {
                const Vector4 clip = viewProjection * Vector4(point.x, point.y, point.z, 1.0f);
                const unsigned beyond = (clip.x > clip.w ? 1u : 0u) | (clip.x < -clip.w ? 2u : 0u) | (clip.y > clip.w ? 4u : 0u) |
                                        (clip.y < -clip.w ? 8u : 0u) | (clip.z > clip.w ? 16u : 0u) | (clip.z < -clip.w ? 32u : 0u);
                beyondAll &= beyond;
            }
            const bool outside = beyondAll != 0;
            if (!outside) out.insert(entity);
        }
        return out;
    }

    // the selected GameObjects of the scene and everything under them
    std::unordered_set<Entity> selectedEntities(Project* project, SceneProject* sceneProject, const std::vector<Entity>& order) {
        const std::vector<Entity> selected = project->getSelectedEntities(sceneProject->id);
        const std::unordered_set<Entity> roots(selected.begin(), selected.end());
        std::unordered_set<Entity> out;
        for (Entity entity : order) {
            for (Entity at = entity; at != NULL_ENTITY; at = parentOf(sceneProject->scene, at)) {
                if (roots.count(at)) {
                    out.insert(entity);
                    break;
                }
            }
        }
        return out;
    }

    // ---- the Scene Check's rules (docs/specs/scene-check-presets-build-content.md R1)

    // a referrer GUID for the edge walk of a scene that may never have been saved (the edges'
    // validity needs one; the rule reads only their targets and GameObjects)
    const Guid kSceneCheckReferrer(0x5ce4ec4ec4ec4ec4ULL, 0x5ce4ec4ec4ec4ec4ULL);

    void checkMissingAssets(Ctx& c) {
        std::vector<DepEdge> edges;
        c.project->collectRegistryEdges(c.scene, kSceneCheckReferrer, DepEdgeKind::SceneComponent, edges);
        const AssetDatabase& database = c.project->getAssetDatabase();
        std::unordered_map<Entity, std::vector<Finding>> byEntity;
        for (const DepEdge& edge : edges) {
            const Entity entity = (Entity)edge.entity;
            if (edge.entity == 0 || !c.scene->isEntityCreated(entity) || !c.covers(entity)) continue;
            if (!MissingAssetTracker::isMissing(database, edge)) continue;
            const MissingAssetTracker::Referrer referrer = MissingAssetTracker::referrerOf(edge);
            Finding finding;
            finding.rule = "missing_asset";
            finding.kind = "missing_reference";
            finding.status = Status::Fail;
            finding.entity = entity;
            finding.property = (referrer.component.empty() ? std::string() : referrer.component + ".") + referrer.field;
            finding.id = finding.rule + "/" + finding.kind + "/" + c.path(entity) + "." + finding.property;
            const std::string target = !edge.targetPath.empty() ? edge.targetPath : "GUID " + edge.target.str();
            finding.message = c.name(entity) + ": " + finding.property + " references " + target + ", which the project does not have";
            finding.fix = "restore the file, or point " + finding.property + " at another asset (list_missing_assets lists every user of " + target + ")";
            byEntity[entity].push_back(std::move(finding));
        }
        for (Entity entity : c.order) {
            auto it = byEntity.find(entity);
            if (it == byEntity.end()) continue;
            for (Finding& finding : it->second) c.add(std::move(finding));
        }
    }

    // one component of two GameObjects holds the same values: field by field through its reflection
    // table (what a scene saves: no runtime state, no computed world values), else by its encode
    bool sameComponentValues(Scene* scene, Entity a, Entity b, ComponentType type) {
        const reflect::ComponentDesc* desc = reflect::find(type);
        constexpr uint32_t skipped = reflect::Proxy | reflect::NoSave | reflect::Derived | reflect::NotWritten | reflect::Transient;
        bool comparable = desc && desc->find && !desc->codec && !desc->extraProperties;
        for (size_t i = 0; comparable && i < desc->body.fields.size(); i++) {
            const reflect::FieldDesc& field = desc->body.fields[i];
            if (!(field.flags & skipped) && (!field.ops || !field.ops->equals)) comparable = false;
        }
        if (comparable) {
            void* x = desc->find(scene, a);
            void* y = desc->find(scene, b);
            if (!x || !y) return false;
            for (const reflect::FieldDesc& field : desc->body.fields) {
                if (field.flags & skipped) continue;
                if (!field.ops->equals(field.ref(x), field.ref(y), 0.0f)) return false;
            }
            return true;
        }
        return YAML::Dump(EntityClipboard::encodeComponent(scene, a, type)) == YAML::Dump(EntityClipboard::encodeComponent(scene, b, type));
    }

    // every component but the Transform holds the same values
    bool sameComponents(Scene* scene, Entity a, Entity b, const std::vector<ComponentType>& types) {
        for (ComponentType type : types) {
            if (type != ComponentType::Transform && !sameComponentValues(scene, a, b, type)) return false;
        }
        return true;
    }

    float rotationDegrees(const Quaternion& a, const Quaternion& b) {
        const float dot = std::fabs(a.w * b.w + a.x * b.x + a.y * b.y + a.z * b.z);
        return 2.0f * std::acos(std::min(1.0f, dot)) * 57.29578f;
    }

    bool sameTransform(const Transform& a, const Transform& b, float epsilon) {
        for (unsigned i = 0; i < 3; i++) {
            if (std::fabs(a.position[i] - b.position[i]) > epsilon) return false;
            if (std::fabs(a.scale[i] - b.scale[i]) > epsilon) return false;
        }
        return rotationDegrees(a.rotation, b.rotation) * 0.01f <= epsilon;
    }

    // every GameObject of the scene a component references, and the first referrer of each
    // (reflection fields, lists and structs included, and script properties)
    std::unordered_map<Entity, Entity> referencedBy(Ctx& c) {
        std::unordered_map<Entity, Entity> out;
        for (Entity entity : c.order) {
            for (ComponentType type : Catalog::findComponents(c.scene, entity)) {
                presets::forEachEntityReference(c.scene, entity, type, [&](Entity target) {
                    // a GameObject's own Transform parent is the hierarchy, not a reference
                    if (target != NULL_ENTITY && target != entity && (type != ComponentType::Transform || target != parentOf(c.scene, entity)))
                        out.emplace(target, entity);
                });
            }
        }
        return out;
    }

    // the GameObjects whose parent is each one, in hierarchy order
    std::unordered_map<Entity, std::vector<Entity>> childrenOf(Ctx& c) {
        std::unordered_map<Entity, std::vector<Entity>> out;
        for (Entity entity : c.order) {
            const Entity parent = parentOf(c.scene, entity);
            if (parent != NULL_ENTITY) out[parent].push_back(entity);
        }
        return out;
    }

    // two GameObjects and everything under them hold the same: the same components and values, and
    // children that match one by one in order (their local transforms within epsilon)
    bool sameSubtree(Ctx& c, const std::unordered_map<Entity, std::vector<Entity>>& children, Entity a, Entity b, float epsilon, int depth) {
        if (depth > 64 || !(c.scene->getSignature(a) == c.scene->getSignature(b))) return false;
        if (!sameTransform(c.scene->getComponent<Transform>(a), c.scene->getComponent<Transform>(b), epsilon)) return false;
        if (!sameComponents(c.scene, a, b, Catalog::findComponents(c.scene, a))) return false;
        static const std::vector<Entity> none;
        auto ia = children.find(a);
        auto ib = children.find(b);
        const std::vector<Entity>& ca = ia != children.end() ? ia->second : none;
        const std::vector<Entity>& cb = ib != children.end() ? ib->second : none;
        if (ca.size() != cb.size()) return false;
        for (size_t i = 0; i < ca.size(); i++) {
            if (!sameSubtree(c, children, ca[i], cb[i], epsilon, depth + 1)) return false;
        }
        return true;
    }

    void checkStackedDuplicates(Ctx& c) {
        // siblings with the same component set, then a sweep along x within epsilon: linear in
        // GameObjects but for crowds stacked on one x
        struct Candidate {
            Entity entity;
            size_t order;
        };
        const std::unordered_map<Entity, std::vector<Entity>> children = childrenOf(c);
        // grouped by parent and component set (the signature: no per-component lookup); a childless
        // GameObject with only a Transform holds nothing to duplicate (a marker)
        std::map<std::pair<Entity, std::string>, std::vector<Candidate>> groups;
        const ComponentId transformId = Catalog::getComponentId(c.scene, ComponentType::Transform);
        for (size_t i = 0; i < c.order.size(); i++) {
            const Entity entity = c.order[i];
            Signature signature = c.scene->getSignature(entity);
            if (signature.count() <= (signature.test(transformId) ? 1u : 0u) && !children.count(entity)) continue;
            groups[{parentOf(c.scene, entity), signature.to_string()}].push_back({entity, i});
        }
        const float epsilon = std::max(0.0f, c.options->epsilon);
        std::map<size_t, std::pair<Entity, Entity>> copies;   // hierarchy order -> (copy, original)
        for (auto& [key, members] : groups) {
            if (members.size() < 2) continue;
            std::sort(members.begin(), members.end(), [&](const Candidate& a, const Candidate& b) {
                const float ax = c.scene->getComponent<Transform>(a.entity).position.x;
                const float bx = c.scene->getComponent<Transform>(b.entity).position.x;
                return ax != bx ? ax < bx : a.order < b.order;
            });
            std::unordered_set<Entity> flagged;
            for (size_t i = 0; i < members.size(); i++) {
                const Transform& a = c.scene->getComponent<Transform>(members[i].entity);
                for (size_t j = i + 1; j < members.size(); j++) {
                    const Transform& b = c.scene->getComponent<Transform>(members[j].entity);
                    if (b.position.x - a.position.x > epsilon) break;
                    if (!sameTransform(a, b, epsilon)) continue;
                    // the later one in hierarchy order is the copy
                    const Candidate& first = members[i].order < members[j].order ? members[i] : members[j];
                    const Candidate& later = members[i].order < members[j].order ? members[j] : members[i];
                    if (flagged.count(later.entity) || !sameSubtree(c, children, first.entity, later.entity, epsilon, 0)) continue;
                    flagged.insert(later.entity);
                    copies[later.order] = {later.entity, first.entity};
                }
            }
        }
        if (copies.empty()) return;
        // a fix deletes the copy and its subtree: not one that anything references, nor a member of
        // a prefab instance (the duplicate is the prefab's)
        const std::unordered_map<Entity, Entity> referenced = referencedBy(c);
        auto referrerOfSubtree = [&](Entity root) -> std::pair<Entity, Entity> {
            std::vector<Entity> stack{root};
            while (!stack.empty()) {
                const Entity at = stack.back();
                stack.pop_back();
                auto it = referenced.find(at);
                if (it != referenced.end()) return {at, it->second};
                auto kids = children.find(at);
                if (kids != children.end()) stack.insert(stack.end(), kids->second.begin(), kids->second.end());
            }
            return {NULL_ENTITY, NULL_ENTITY};
        };
        for (const auto& [order, pair] : copies) {
            const auto [copy, original] = pair;
            if (!c.covers(copy)) continue;
            Finding finding;
            finding.rule = "stacked_duplicates";
            finding.kind = "duplicate";
            finding.status = Status::Warn;
            finding.entity = copy;
            finding.id = finding.rule + "/" + finding.kind + "/" + c.path(copy);
            finding.message = c.name(copy) + " is a copy of " + c.quoted(original) +
                              " on the same spot (same components, values and children)";
            PrefabObjectRef prefab;
            const auto [target, referrer] = referrerOfSubtree(copy);
            if (c.project->findPrefabObject(c.sceneProject->id, copy, prefab) && !prefab.isRoot) {
                finding.fix = "it is part of the prefab " + FileUtils::pathToGenericUtf8(prefab.path) +
                              ": open it (prefab_mode) and delete the copy there, once for every instance";
            } else if (referrer != NULL_ENTITY) {
                finding.fix = c.quoted(referrer) + " references " + c.quoted(target) +
                              (target == copy ? std::string() : " (inside the copy)") + ": point it at " + c.quoted(original) +
                              " first, then delete the copy (delete_entities {\"entities\": [" + c.quoted(copy) + "]})";
            } else {
                finding.fix = "delete it if the copy is a mistake (delete_entities {\"entities\": [" + c.quoted(copy) + "]})";
                finding.fixAction = "Delete " + c.quoted(copy);
            }
            c.add(std::move(finding));
        }
    }

    // what a zero scale breaks: something drawn or colliding, or children
    bool drawsOrCollides(Scene* scene, Entity entity) {
        static const ComponentType kinds[] = {
            ComponentType::MeshComponent, ComponentType::ModelComponent, ComponentType::SpriteComponent, ComponentType::UIComponent,
            ComponentType::ImageComponent, ComponentType::TextComponent, ComponentType::InstancedMeshComponent,
            ComponentType::ParticleSystemComponent, ComponentType::TilemapComponent, ComponentType::LineRendererComponent,
            ComponentType::TrailRendererComponent, ComponentType::Rigidbody2DComponent, ComponentType::RigidbodyComponent,
            ComponentType::PolygonComponent, ComponentType::MeshPolygonComponent, ComponentType::TerrainComponent,
            ComponentType::PointsComponent};
        const Signature signature = scene->getSignature(entity);
        for (ComponentType type : kinds) {
            if (signature.test(Catalog::getComponentId(scene, type))) return true;
        }
        return false;
    }

    void checkZeroScale(Ctx& c, const std::unordered_set<Entity>& parents) {
        for (Entity entity : c.order) {
            if (!c.covers(entity)) continue;
            const Transform& transform = c.scene->getComponent<Transform>(entity);
            std::string axes;
            for (unsigned i = 0; i < 3; i++) {
                if (std::fabs(transform.scale[i]) < 1e-6f) axes += "xyz"[i];
            }
            if (axes.empty() || (!parents.count(entity) && !drawsOrCollides(c.scene, entity))) continue;
            Finding finding;
            finding.rule = "zero_scale";
            finding.kind = "axis";
            finding.status = Status::Fail;
            finding.entity = entity;
            finding.id = finding.rule + "/" + finding.kind + "/" + c.path(entity);
            finding.message = c.name(entity) + " has a scale of 0 on " + axes + ": it and its children cannot be seen or hit";
            finding.fix = "set_transform {\"entity\": " + c.quoted(entity) + ", \"scale\": [...]} with no zero axis";
            finding.fixAction = "Set scale " + axes + " of " + c.quoted(entity) + " to 1";
            c.add(std::move(finding));
        }
    }

    void checkEmptyObjects(Ctx& c, const std::unordered_set<Entity>& parents) {
        // what any component of the scene references (a spawn point, a follow target, a particle
        // collision plane, a script's list of targets) is not empty
        const std::unordered_map<Entity, Entity> referenced = referencedBy(c);
        for (Entity entity : c.order) {
            if (!c.covers(entity) || parents.count(entity) || referenced.count(entity)) continue;
            if (Catalog::findComponents(c.scene, entity).size() != 1) continue;
            Finding finding;
            finding.rule = "empty_objects";
            finding.kind = "empty";
            finding.status = Status::Warn;
            finding.entity = entity;
            finding.id = finding.rule + "/" + finding.kind + "/" + c.path(entity);
            finding.message = c.name(entity) + " has only a Transform, no children, and nothing references it";
            PrefabObjectRef prefab;
            if (c.project->findPrefabObject(c.sceneProject->id, entity, prefab)) {
                finding.fix = "it is part of the prefab " + FileUtils::pathToGenericUtf8(prefab.path) + ": delete it there (prefab_mode), or keep it";
            } else {
                finding.fix = "delete it, or keep it as a marker";
                finding.fixAction = "Delete " + c.quoted(entity);
            }
            c.add(std::move(finding));
        }
    }

    // ---- reachable

    bool namedPlayer(Ctx& c, Entity entity) {
        if (lowered(c.scene->getEntityName(entity)) == "player") return true;
        const PrefabComponent* component = c.scene->findComponent<PrefabComponent>(entity);
        return component && lowered(fs::path(component->path).stem().string()) == "player";
    }

    bool checkReachable(Ctx& c, const std::vector<PlacedObject>& objects, const std::vector<ValuesLayer>& all, Result& result) {
        const Options& options = *c.options;
        Entity start = options.start;
        if (start == NULL_ENTITY) {
            for (const PlacedObject& object : objects) {
                if (c.covers(object.entity) && namedPlayer(c, object.entity)) {
                    start = object.entity;
                    break;
                }
            }
            if (start == NULL_ENTITY) {
                for (Entity entity : c.order) {
                    if (c.covers(entity) && namedPlayer(c, entity)) {
                        start = entity;
                        break;
                    }
                }
            }
        }
        if (start == NULL_ENTITY || !c.scene->isEntityCreated(start)) {
            result.error = problem("unresolved_reference", "start", "no start for reachable: no object in scope is named Player or is an instance of a player prefab",
                                   "pass start: the GameObject the player starts as (its path or id)");
            return false;
        }
        // the Grid it moves on: its Object Layer's, else the nearest one above it, else the scope's
        Entity grid = NULL_ENTITY;
        for (const PlacedObject& object : objects) {
            if (object.entity == start) grid = object.grid;
        }
        if (grid == NULL_ENTITY) grid = gridOf(c.scene, start);
        if (grid == NULL_ENTITY && c.scopeKind == ScopeKind::Grid) grid = c.scope;
        if (grid == NULL_ENTITY) {
            for (const ValuesLayer& layer : all) {
                if (c.covers(layer.entity) && layer.grid != NULL_ENTITY) {
                    grid = layer.grid;
                    break;
                }
            }
        }
        CellCoord startCell;
        if (grid == NULL_ENTITY || !objectCell(c.scene, start, grid, startCell)) {
            result.error = problem("invalid_value", "start", c.name(start) + " is on no Grid with a Values layer: reachable reads a Values layer's solid cells",
                                   "check a Level or Grid that has a Values layer, with start on it");
            return false;
        }
        result.start = start;
        result.startCell = startCell;

        // the targets and their cells
        std::vector<std::pair<Entity, CellCoord>> targets;
        if (!options.targets.empty()) {
            for (Entity target : options.targets) {
                CellCoord cell;
                if (target != start && c.scene->isEntityCreated(target) && objectCell(c.scene, target, grid, cell)) targets.emplace_back(target, cell);
            }
        } else {
            for (const PlacedObject& object : objects) {
                if (object.entity != start && object.grid == grid && c.covers(object.entity)) targets.emplace_back(object.entity, object.cell);
            }
        }

        // the area: the Values layers' bounds under a Level, else their values and the objects
        std::vector<const ValuesLayer*> layers;
        for (const ValuesLayer& layer : all) {
            if (layer.grid == grid && layer.table.known()) layers.push_back(&layer);
        }
        CellRect area;
        bool bounded = false;
        for (const ValuesLayer* layer : layers) {
            if (!layer->bounds.bounded) continue;
            if (!bounded) area = layer->bounds.cells;
            else {
                area.merge(CellCoord{layer->bounds.cells.minX, layer->bounds.cells.minY});
                area.merge(CellCoord{layer->bounds.cells.maxX, layer->bounds.cells.maxY});
            }
            bounded = true;
        }
        if (!bounded) {
            for (const ValuesLayer* layer : layers) {
                const CellRect used = layer->component->cells.read().usedRectWithTerrain();
                if (used.isEmpty()) continue;
                area.merge(CellCoord{used.minX, used.minY});
                area.merge(CellCoord{used.maxX, used.maxY});
            }
            area.merge(startCell);
            for (const auto& target : targets) area.merge(target.second);
            if (options.movement.mode == MovementMode::Platformer) area.maxY += std::max(0, options.movement.jumpHeight) + 1;
        }
        if (area.exceeds(kRegionCells)) {
            result.error = problem("invalid_value", "entity", "the area reachable searches has " + std::to_string(area.area()) + " cells, over " +
                                                                  std::to_string(kRegionCells),
                                   "check one Level (entity) instead of the whole scene");
            return false;
        }
        ReachMap map(area);
        for (int32_t y = area.minY; y <= area.maxY; y++) {
            for (int32_t x = area.minX; x <= area.maxX; x++) {
                ReachCell kind = ReachCell::Open;
                for (const ValuesLayer* layer : layers) {
                    const TileValueCollision collision = collisionAt(*layer, CellCoord{x, y});
                    if (collision == TileValueCollision::Solid) kind = ReachCell::Solid;
                    else if (collision == TileValueCollision::OneWay && kind == ReachCell::Open) kind = ReachCell::OneWay;
                }
                if (kind != ReachCell::Open) map.set(CellCoord{x, y}, kind);
            }
        }
        const Reach reach = reachFrom(map, options.movement, startCell);
        const bool platformer = options.movement.mode == MovementMode::Platformer;
        for (const auto& [target, cell] : targets) {
            if (targetReached(map, options.movement, reach, cell)) continue;
            Finding finding;
            finding.rule = "reachable";
            finding.kind = "unreachable";
            finding.status = Status::Warn;
            finding.entity = target;
            setCells(finding, grid, {cell}, options.cellLimit);
            finding.nearest = nearestReached(reach, cell);
            finding.id = "reachable/unreachable/" + c.path(target);
            finding.message = c.name(target) + " in cell " + cellText(cell) + " cannot be reached from " + c.name(start) + " in cell " + cellText(startCell) +
                              (platformer ? " (platformer: jump height " + std::to_string(options.movement.jumpHeight) + ", jump distance " +
                                                std::to_string(options.movement.jumpDistance) + ")"
                                          : std::string(" (top down)")) +
                              (finding.nearest ? "; the nearest cell reached is " + cellText(*finding.nearest) : std::string("; nothing is reached"));
            finding.fix = "open a path to it (clear solid cells or add a platform near " +
                          (finding.nearest ? cellText(*finding.nearest) : cellText(startCell)) + "), or move it; the model ignores ladders and moving platforms";
            c.add(std::move(finding));
        }
        return true;
    }

}

// ---- names

const char* statusName(Status status) {
    switch (status) {
        case Status::Pass: return "PASS";
        case Status::Warn: return "WARN";
        case Status::Fail: return "FAIL";
    }
    return "PASS";
}

const std::vector<std::string>& ruleIds() {
    static const std::vector<std::string> ids = {"references", "fields", "bounds", "coverage", "collision", "seams", "limits",
                                                 "missing_asset", "stacked_duplicates", "zero_scale", "empty_objects", "reachable"};
    return ids;
}

bool isRule(const std::string& id) {
    const std::vector<std::string>& ids = ruleIds();
    return std::find(ids.begin(), ids.end(), id) != ids.end();
}

bool isOptInRule(const std::string& id) {
    return id == "reachable" || id == "empty_objects";
}

const char* onlyName(Only only) {
    switch (only) {
        case Only::Visible: return "visible";
        case Only::Selection: return "selection";
        default: return "scene";
    }
}

bool onlyFromName(const std::string& name, Only& out) {
    if (name == "scene") out = Only::Scene;
    else if (name == "visible") out = Only::Visible;
    else if (name == "selection") out = Only::Selection;
    else return false;
    return true;
}

bool movementModeFromName(const std::string& name, MovementMode& out) {
    if (name == "platformer") {
        out = MovementMode::Platformer;
        return true;
    }
    if (name == "top_down") {
        out = MovementMode::TopDown;
        return true;
    }
    return false;
}

const char* scopeKindName(ScopeKind kind) {
    switch (kind) {
        case ScopeKind::Scene: return "scene";
        case ScopeKind::LevelWorld: return "level_world";
        case ScopeKind::Level: return "level";
        case ScopeKind::Grid: return "grid";
    }
    return "scene";
}

// ---- §6.7

ReachMap::ReachMap(CellRect area): area(area) {
    if (!area.isEmpty()) cells.assign((size_t)area.area(), ReachCell::Open);
}

ReachCell ReachMap::at(CellCoord cell) const {
    if (!area.contains(cell)) return ReachCell::Open;
    return cells[(size_t)((int64_t)(cell.y - area.minY) * area.width() + (cell.x - area.minX))];
}

void ReachMap::set(CellCoord cell, ReachCell kind) {
    if (!area.contains(cell)) return;
    cells[(size_t)((int64_t)(cell.y - area.minY) * area.width() + (cell.x - area.minX))] = kind;
}

bool ReachMap::standable(CellCoord cell) const {
    if (blocked(cell)) return false;
    const ReachCell below = at(CellCoord{cell.x, cell.y - 1});
    return below == ReachCell::Solid || below == ReachCell::OneWay;
}

bool Reach::has(CellCoord cell) const {
    if (!area.contains(cell)) return false;
    return reached[(size_t)((int64_t)(cell.y - area.minY) * area.width() + (cell.x - area.minX))] != 0;
}

Reach reachFrom(const ReachMap& map, const Movement& movement, CellCoord start) {
    Reach reach;
    reach.area = map.area;
    if (map.area.isEmpty()) return reach;
    reach.reached.assign((size_t)map.area.area(), 0);
    const auto indexOf = [&](CellCoord cell) {
        return (size_t)((int64_t)(cell.y - map.area.minY) * map.area.width() + (cell.x - map.area.minX));
    };
    if (!map.area.contains(start) || map.blocked(start)) return reach;
    std::deque<CellCoord> queue;
    if (movement.mode == MovementMode::TopDown) {
        reach.start = start;
        reach.reached[indexOf(start)] = 1;
        queue.push_back(start);
        while (!queue.empty()) {
            const CellCoord cell = queue.front();
            queue.pop_front();
            const CellCoord next[4] = {{cell.x + 1, cell.y}, {cell.x - 1, cell.y}, {cell.x, cell.y + 1}, {cell.x, cell.y - 1}};
            for (const CellCoord& to : next) {
                if (!map.area.contains(to) || map.blocked(to) || reach.reached[indexOf(to)]) continue;
                reach.reached[indexOf(to)] = 1;
                queue.push_back(to);
            }
        }
        return reach;
    }

    // platformer: a start in the air falls to the first standable cell below it
    CellCoord at = start;
    while (map.area.contains(at) && !map.blocked(at) && !map.standable(at)) at.y--;
    if (!map.area.contains(at) || !map.standable(at)) return reach;
    reach.start = at;
    const int height = std::max(0, movement.jumpHeight);
    const int distance = std::max(0, movement.jumpDistance);
    // the standable cells per column, bottom up
    std::vector<std::vector<int32_t>> columns((size_t)map.area.width());
    for (int32_t x = map.area.minX; x <= map.area.maxX; x++) {
        for (int32_t y = map.area.minY; y <= map.area.maxY; y++) {
            if (map.standable(CellCoord{x, y})) columns[(size_t)(x - map.area.minX)].push_back(y);
        }
    }
    reach.reached[indexOf(at)] = 1;
    queue.push_back(at);
    while (!queue.empty()) {
        const CellCoord from = queue.front();
        queue.pop_front();
        const auto visit = [&](CellCoord to) {
            if (reach.reached[indexOf(to)]) return;
            reach.reached[indexOf(to)] = 1;
            queue.push_back(to);
        };
        // walk
        for (int dx : {-1, 1}) {
            const CellCoord to{from.x + dx, from.y};
            if (map.area.contains(to) && map.standable(to)) visit(to);
        }
        // jump or drop
        for (int dx = -distance; dx <= distance; dx++) {
            const int32_t x = from.x + dx;
            if (x < map.area.minX || x > map.area.maxX) continue;
            for (int32_t y : columns[(size_t)(x - map.area.minX)]) {
                if (y > from.y + height) break;
                const CellCoord to{x, y};
                if (to == from || reach.reached[indexOf(to)]) continue;
                const int32_t top = std::max(from.y, y) + 1;
                bool clear = true;
                for (int32_t row = from.y + 1; row <= top && clear; row++) clear = !map.blocked(CellCoord{from.x, row});
                const int32_t step = x >= from.x ? 1 : -1;
                for (int32_t column = from.x; clear; column += step) {
                    clear = !map.blocked(CellCoord{column, top});
                    if (column == x) break;
                }
                if (clear) visit(to);
            }
        }
    }
    return reach;
}

bool targetReached(const ReachMap& map, const Movement& movement, const Reach& reach, CellCoord target) {
    if (reach.has(target)) return true;
    if (movement.mode != MovementMode::Platformer || map.blocked(target)) return false;
    // a target in the air: reached when one jumps up to it from a reached cell below it
    for (int dy = 1; dy <= std::max(0, movement.jumpHeight); dy++) {
        const CellCoord below{target.x, target.y - dy};
        if (map.blocked(below)) return false;
        if (reach.has(below) && map.standable(below)) return true;
    }
    return false;
}

std::optional<CellCoord> nearestReached(const Reach& reach, CellCoord target) {
    std::optional<CellCoord> best;
    int64_t bestDistance = 0;
    if (reach.area.isEmpty()) return best;
    // row order from the bottom, x ascending: a tie keeps the first, the lower row then the left cell
    for (int32_t y = reach.area.minY; y <= reach.area.maxY; y++) {
        for (int32_t x = reach.area.minX; x <= reach.area.maxX; x++) {
            if (!reach.has(CellCoord{x, y})) continue;
            const int64_t dx = (int64_t)x - target.x, dy = (int64_t)y - target.y;
            const int64_t distance = dx * dx + dy * dy;
            if (!best || distance < bestDistance) {
                best = CellCoord{x, y};
                bestDistance = distance;
            }
        }
    }
    return best;
}

// ---- helpers for the callers

Entity checkScopeOf(Scene* scene, Entity edited) {
    if (!scene || edited == NULL_ENTITY) return NULL_ENTITY;
    const Entity level = levels::levelOf(scene, edited);
    if (level != NULL_ENTITY) return level;
    const Entity grid = levelcheckdetail::gridOf(scene, edited);
    return grid != NULL_ENTITY ? grid : edited;
}

bool cellsWorldBounds(Scene* scene, Entity layer, const std::vector<CellCoord>& cells, Vector3& min, Vector3& max) {
    const Entity grid = scene ? levelcheckdetail::gridOf(scene, layer) : NULL_ENTITY;
    const Transform* transform = grid != NULL_ENTITY ? scene->findComponent<Transform>(grid) : nullptr;
    if (!transform || cells.empty()) return false;
    const TileGridSpec spec = levelcheckdetail::specOf(scene, grid);
    bool first = true;
    for (const CellCoord& cell : cells) {
        TilePoint low, high;
        tilegrid::cellBounds(spec, cell, low, high);
        for (const TilePoint& corner : {low, high}) {
            float local[3] = {0.0f, 0.0f, 0.0f};
            tilegrid::planeToLocal(spec, corner, local);
            const Vector3 world = transform->modelMatrix * Vector3(local[0], local[1], local[2]);
            if (first) {
                min = max = world;
                first = false;
            }
            min = Vector3(std::min(min.x, world.x), std::min(min.y, world.y), std::min(min.z, world.z));
            max = Vector3(std::max(max.x, world.x), std::max(max.y, world.y), std::max(max.z, world.z));
        }
    }
    return true;
}

// ---- results

size_t Result::count(Status status) const {
    size_t n = 0;
    for (const Finding& finding : findings) n += finding.status == status ? 1 : 0;
    return n;
}

const Finding* Result::worst() const {
    for (const Finding& finding : findings) {
        if (finding.status == Status::Fail) return &finding;
    }
    for (const Finding& finding : findings) {
        if (finding.status == Status::Warn) return &finding;
    }
    return nullptr;
}

Result run(Project* project, uint32_t sceneId, const Options& options) {
    Result result;
    SceneProject* sceneProject = project ? project->getScene(sceneId) : nullptr;
    if (!sceneProject || !sceneProject->scene) {
        result.error = levelcheckdetail::problem("invalid_value", "scene", "the scene is not loaded", "open the scene first (open_scene)");
        return result;
    }
    std::vector<std::string> rules = options.rules;
    for (const std::string& rule : rules) {
        if (!isRule(rule)) {
            std::string names;
            for (const std::string& id : ruleIds()) names += (names.empty() ? "" : ", ") + id;
            result.error = levelcheckdetail::problem("invalid_value", "rules", "\"" + rule + "\" is no rule of check_level", "use one of: " + names);
            return result;
        }
    }
    if (rules.empty()) {
        for (const std::string& id : ruleIds()) {
            if (!isOptInRule(id)) rules.push_back(id);
        }
    }
    const auto wants = [&](const char* id) { return std::find(rules.begin(), rules.end(), id) != rules.end(); };

    levelcheckdetail::Ctx c;
    c.project = project;
    c.sceneProject = sceneProject;
    c.scene = sceneProject->scene;
    c.options = &options;
    Scene* scene = c.scene;
    // world positions as a frame would leave them (an edit of this frame moved them)
    updateWorldTransforms(*scene);

    // the scope
    c.scope = options.scope;
    if (c.scope != NULL_ENTITY) {
        if (!scene->isEntityCreated(c.scope)) {
            result.error = levelcheckdetail::problem("unknown_level", "entity", "GameObject " + std::to_string(c.scope) + " does not exist",
                                   "pass a Level World, a Level or a Grid, or no entity for the whole scene");
            return result;
        }
        if (scene->findComponent<LevelWorldComponent>(c.scope)) c.scopeKind = ScopeKind::LevelWorld;
        else if (scene->findComponent<LevelComponent>(c.scope)) c.scopeKind = ScopeKind::Level;
        else if (scene->findComponent<GridComponent>(c.scope)) c.scopeKind = ScopeKind::Grid;
        else {
            result.error = levelcheckdetail::problem("unknown_level", "entity", "\"" + scene->getEntityName(c.scope) + "\" is no Level World, Level or Grid",
                                   "pass a Level World, a Level or a Grid (get_tilemap lists a Level World's Levels), or no entity for the whole scene");
            return result;
        }
    }
    result.scopeKind = c.scopeKind;

    // the scene's GameObjects in hierarchy order (the Transform array keeps it)
    std::unordered_set<Entity> owned(sceneProject->entities.begin(), sceneProject->entities.end());
    auto transforms = scene->getComponentArray<Transform>();
    for (size_t i = 0; i < transforms->size(); i++) {
        const Entity entity = transforms->getEntity(i);
        if (entity != NULL_ENTITY && owned.count(entity)) c.order.push_back(entity);
    }
    // R4: the visible part or the selection narrows the scope further
    std::unordered_set<Entity> only;
    if (options.only == Only::Visible) only = levelcheckdetail::visibleEntities(sceneProject, c.order);
    else if (options.only == Only::Selection) only = levelcheckdetail::selectedEntities(project, sceneProject, c.order);
    for (Entity entity : c.order) {
        if (c.scope != NULL_ENTITY && !levelcheckdetail::isUnder(scene, entity, c.scope)) continue;
        if (options.only != Only::Scene && !only.count(entity)) continue;
        c.inScope.insert(entity);
    }
    c.paths = mcp::McpRefs::entityPaths(sceneProject);
    std::unordered_set<Entity> parents;
    for (Entity entity : c.order) {
        const Entity parent = levelcheckdetail::parentOf(scene, entity);
        if (parent != NULL_ENTITY) parents.insert(parent);
    }

    const std::vector<levelcheckdetail::ValuesLayer> values = levelcheckdetail::valuesLayers(c, [](Entity) { return true; });
    const std::vector<levelcheckdetail::PlacedObject> objects = levelcheckdetail::placedObjects(c);
    for (const std::string& rule : ruleIds()) {
        if (!wants(rule.c_str())) continue;
        const size_t before = c.findings.size();
        if (rule == "references") levelcheckdetail::checkScripts(c, true, false);
        else if (rule == "fields") levelcheckdetail::checkScripts(c, false, true);
        else if (rule == "bounds") levelcheckdetail::checkBounds(c, objects, values);
        else if (rule == "coverage") levelcheckdetail::checkCoverage(c);
        else if (rule == "collision") levelcheckdetail::checkCollision(c, values);
        else if (rule == "seams") levelcheckdetail::checkSeams(c, values);
        else if (rule == "limits") levelcheckdetail::checkLimits(c);
        else if (rule == "missing_asset") levelcheckdetail::checkMissingAssets(c);
        else if (rule == "stacked_duplicates") levelcheckdetail::checkStackedDuplicates(c);
        else if (rule == "zero_scale") levelcheckdetail::checkZeroScale(c, parents);
        else if (rule == "empty_objects") levelcheckdetail::checkEmptyObjects(c, parents);
        else if (rule == "reachable" && !levelcheckdetail::checkReachable(c, objects, values, result)) return result;
        RuleSummary summary;
        summary.rule = rule;
        summary.findings = c.findings.size() - before;
        for (size_t i = before; i < c.findings.size(); i++) summary.status = levelcheckdetail::worse(summary.status, c.findings[i].status);
        result.verdict = levelcheckdetail::worse(result.verdict, summary.status);
        result.rules.push_back(summary);
    }
    // ids stay unique when two GameObjects share a path: the second is "<id>#2"
    std::unordered_map<std::string, int> seen;
    for (Finding& finding : c.findings) {
        const int n = ++seen[finding.id];
        if (n > 1) finding.id += "#" + std::to_string(n);
    }
    result.findings = std::move(c.findings);
    return result;
}

// ---- fixes (R2, R3)

namespace levelcheckdetail {

    // the fixes as one named undo step ("Scene Check: Fix 3 problems")
    class SceneCheckFixCmd : public MultiPropertyCmd {
    public:
        explicit SceneCheckFixCmd(std::string name) : stepName(std::move(name)) {}
        std::string describe() const override { return stepName; }
        const char* typeName() const override { return "SceneCheckFixCmd"; }

    private:
        std::string stepName;
    };

    bool deletedWith(Scene* scene, Entity entity, const std::unordered_set<Entity>& deleted) {
        for (Entity at = entity; at != NULL_ENTITY; at = parentOf(scene, at)) {
            if (deleted.count(at)) return true;
        }
        return false;
    }

    // a script property's fix on a copy of the scripts: the dead reference cleared, the number clamped
    void fixScriptProperty(Project* project, Scene* scene, uint32_t sceneId, std::vector<ScriptEntry>& scripts, const Finding& finding) {
        if (finding.scriptIndex < 0 || (size_t)finding.scriptIndex >= scripts.size()) return;
        ScriptEntry& entry = scripts[(size_t)finding.scriptIndex];
        for (ScriptProperty& property : entry.properties) {
            if (property.name != finding.scriptProperty) continue;
            if (finding.rule == "fields") {
                property.value = scriptPropertyClamped(ScriptFieldInfo::attributes(project, entry, property.name), property.value);
                return;
            }
            auto dead = [&](const EntityReference& ref) {
                const bool here = ref.sceneId == 0 || ref.sceneId == sceneId;
                return ref.entity != NULL_ENTITY && here && !scene->isEntityCreated(ref.entity);
            };
            if (EntityReference* ref = std::get_if<EntityReference>(&property.value)) {
                if (dead(*ref)) *ref = EntityReference{NULL_ENTITY, 0};
            } else if (ScriptPropertyList* list = std::get_if<ScriptPropertyList>(&property.value)) {
                if (finding.element >= 0 && (size_t)finding.element < list->items.size()) {
                    if (EntityReference* item = std::get_if<EntityReference>(&list->items[(size_t)finding.element])) {
                        if (dead(*item)) *item = EntityReference{NULL_ENTITY, 0};
                    }
                }
            }
            return;
        }
    }

}

FixPlan planFixes(const Result& result, const std::vector<std::string>& selectors) {
    FixPlan plan;
    std::unordered_set<std::string> matched;
    for (const Finding& finding : result.findings) {
        bool wanted = false;
        for (const std::string& selector : selectors) {
            if (selector == "all" || selector == finding.id || selector == finding.rule) {
                wanted = true;
                matched.insert(selector);
            }
        }
        if (!wanted) continue;
        if (finding.fixable()) plan.fixes.push_back({finding.id, finding.fixAction});
        else plan.notFixable.emplace_back(finding.id, finding.fix);
    }
    for (const std::string& selector : selectors) {
        if (matched.count(selector)) continue;
        // a rule with no finding or "all" on a clean scene asks for nothing: not unknown
        if (selector == "all" || isRule(selector)) continue;
        plan.unknown.push_back(selector);
    }
    return plan;
}

std::string fixStepName(const Result& result, const FixPlan& plan) {
    if (plan.fixes.size() == 1) {
        for (const Finding& finding : result.findings) {
            if (finding.id == plan.fixes[0].id) return "Scene Check: " + plan.fixes[0].action;
        }
    }
    return "Scene Check: Fix " + std::to_string(plan.fixes.size()) + " problems";
}

bool applyFixes(Project* project, uint32_t sceneId, const Result& result, const FixPlan& plan, std::string& error) {
    SceneProject* sceneProject = project ? project->getScene(sceneId) : nullptr;
    if (!sceneProject || !sceneProject->scene) {
        error = "the scene is not loaded";
        return false;
    }
    Scene* scene = sceneProject->scene;
    std::unordered_map<std::string, const Finding*> byId;
    for (const Finding& finding : result.findings) byId[finding.id] = &finding;

    std::vector<Entity> deletes;
    std::unordered_set<Entity> deleting;
    std::vector<std::pair<Entity, Vector3>> scales;
    std::map<Entity, std::vector<const Finding*>> scriptFixes;
    for (const FixAction& fix : plan.fixes) {
        auto it = byId.find(fix.id);
        if (it == byId.end()) continue;
        const Finding& finding = *it->second;
        if (finding.entity == NULL_ENTITY || !scene->isEntityCreated(finding.entity)) continue;
        if (finding.rule == "stacked_duplicates" || finding.rule == "empty_objects") {
            if (deleting.insert(finding.entity).second) deletes.push_back(finding.entity);
        } else if (finding.rule == "zero_scale") {
            Vector3 scale = scene->getComponent<Transform>(finding.entity).scale;
            for (unsigned i = 0; i < 3; i++) {
                if (std::fabs(scale[i]) < 1e-6f) scale[i] = 1.0f;
            }
            scales.emplace_back(finding.entity, scale);
        } else if (finding.rule == "references" || finding.rule == "fields") {
            scriptFixes[finding.entity].push_back(&finding);
        }
    }
    // a GameObject deleted goes with its children: nothing else of theirs is fixed
    std::vector<Entity> roots;
    for (Entity entity : deletes) {
        const Entity parent = levelcheckdetail::parentOf(scene, entity);
        if (parent == NULL_ENTITY || !levelcheckdetail::deletedWith(scene, parent, deleting)) roots.push_back(entity);
    }

    auto command = std::make_unique<levelcheckdetail::SceneCheckFixCmd>(fixStepName(result, plan));
    for (const auto& [entity, scale] : scales) {
        if (levelcheckdetail::deletedWith(scene, entity, deleting)) continue;
        command->addPropertyCmd<Vector3>(project, sceneId, entity, ComponentType::Transform, "scale", scale);
    }
    for (const auto& [entity, findings] : scriptFixes) {
        if (levelcheckdetail::deletedWith(scene, entity, deleting)) continue;
        const ScriptComponent* component = scene->findComponent<ScriptComponent>(entity);
        if (!component) continue;
        std::vector<ScriptEntry> scripts = component->scripts;
        for (const Finding* finding : findings) levelcheckdetail::fixScriptProperty(project, scene, sceneId, scripts, *finding);
        command->addCommand(std::make_unique<PropertyCmd<std::vector<ScriptEntry>>>(project, sceneId, entity, ComponentType::ScriptComponent,
                                                                                    "scripts", scripts));
    }
    if (!roots.empty()) command->addCommand(std::make_unique<DeleteEntityCmd>(project, sceneId, roots));
    if (command->empty()) {
        error = "none of the planned fixes applies to the scene as it is now";
        return false;
    }
    if (!CommandHandle::get(sceneId)->addCommandNoMerge(command.release())) {
        error = "the fixes could not be applied (nothing changed)";
        return false;
    }
    sceneProject->isModified = true;
    return true;
}

}
