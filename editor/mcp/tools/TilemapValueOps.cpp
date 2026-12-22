// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

#include "mcp/tools/TilemapValueOps.h"

#include "Engine.h"
#include "Project.h"
#include "component/TilemapLayerComponent.h"
#include "mcp/McpRefs.h"
#include "mcp/McpValues.h"
#include "tilemap/RuleLayerContext.h"
#include "tilemap/TileRuleSolver.h"
#include "tilemap/ValueBrush.h"
#include "util/Util.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <map>
#include <set>
#include <span>
#include <sstream>

namespace jasperengine::editor::mcp::tilemapvalueops {

// file-local, in a namespace of its own: a unity build merges the MCP tool sources
namespace {

namespace tm = jasperengine::editor::tilemap;

constexpr const char* kValueGridChars = "#ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789@$%&*+=?!";

Problem valueProblem(const std::string& kind, const std::string& field, const std::string& message, const std::string& fix) {
    Problem p;
    p.kind = kind;
    p.field = field;
    p.message = message;
    p.fix = fix;
    return p;
}

bool valueKey(const Json& object, const char* key) {
    return object.is_object() && object.contains(key) && !object[key].is_null();
}

bool valueCell(const Json& value, CellCoord& out) {
    if (!value.is_array() || value.size() < 2 || !value[0].is_number() || !value[1].is_number()) return false;
    out = CellCoord{value[0].get<int32_t>(), value[1].get<int32_t>()};
    return true;
}

// an op's grid as lines (a multi-line string or lines); blank leading and trailing lines are no rows
bool valueLines(const Json& op, std::vector<std::string>& lines) {
    if (!valueKey(op, "grid")) return false;
    if (op["grid"].is_string()) {
        std::stringstream stream(op["grid"].get<std::string>());
        std::string line;
        while (std::getline(stream, line)) {
            if (!line.empty() && line.back() == '\r') line.pop_back();
            lines.push_back(line);
        }
        while (!lines.empty() && lines.front().find_first_not_of(' ') == std::string::npos) lines.erase(lines.begin());
        while (!lines.empty() && lines.back().find_first_not_of(' ') == std::string::npos) lines.pop_back();
        return true;
    }
    if (op["grid"].is_array()) {
        for (const Json& line : op["grid"]) lines.push_back(line.is_string() ? line.get<std::string>() : std::string());
        return true;
    }
    return false;
}

std::string valueNames(const std::vector<TileValueDef>* table) {
    std::string names;
    if (table) {
        for (const TileValueDef& def : *table) names += (names.empty() ? "" : ", ") + def.name;
    }
    return names;
}

// a value by name or number (null: 0, the eraser); false with unknown_value naming the table's values
bool valueOfJson(const std::vector<TileValueDef>* table, const Json& value, int& out, const std::string& field, Problem& error) {
    const std::string names = valueNames(table);
    const std::string fix = names.empty() ? "add values to the Tile Rules with edit_tile_rules values" : "use one of: " + names + " (null erases)";
    if (value.is_null()) {
        out = TILE_VALUE_EMPTY;
        return true;
    }
    if (value.is_number_integer()) {
        out = value.get<int>();
        const bool known = out == TILE_VALUE_EMPTY ||
                           (out >= MIN_TILE_VALUE && out <= MAX_TILE_VALUE &&
                            (!table || std::any_of(table->begin(), table->end(), [&](const TileValueDef& def) { return def.value == out; })));
        if (known) return true;
        error = valueProblem("unknown_value", field, std::to_string(out) + " is not a value of the layer's Tile Rules", fix);
        return false;
    }
    if (value.is_string() && table) {
        const std::string name = value.get<std::string>();
        for (const TileValueDef& def : *table) {
            if (def.name == name) {
                out = def.value;
                return true;
            }
        }
    }
    error = valueProblem("unknown_value", field, "no value " + value.dump() + " in the layer's Tile Rules" + (table ? "" : " (they did not load: name values by number)"), fix);
    return false;
}

// R127: what the Rule layers reading the values draw nothing on, in `region` (value cells no rule
// added a tile to): "<name>" -> cells
struct ValueGap {
    std::string layer;
    Json entity;
    uint64_t cells = 0;
};

void addGap(std::vector<ValueGap>& gaps, const std::string& layer, const Json& entity, const tilerules::Coverage& coverage) {
    uint64_t cells = 0;
    for (const tilerules::CoverageValue& value : coverage.noTileForValue) cells += value.count;
    if (cells > 0) gaps.push_back(ValueGap{layer, entity, cells});
}

}  // namespace

// ---------------------------------------------------------------- create from a .tilerules

bool ValueEdit::namesTileRules(const Json& args) {
    return valueKey(args, "tileset") && args["tileset"].is_string() && Util::isTileRulesFile(args["tileset"].get<std::string>());
}

bool ValueEdit::resolveCreate(Project* project, const Json& args, bool create, Problem& error) {
    const std::string given = args["tileset"].get<std::string>();
    if (!create) {
        error = valueProblem("invalid_value", "tileset", "a .tilerules tileset makes a new tilemap: it applies with create",
                             "pass create: {name}, or set tileRules (and ruleLayer) on a layer with set_properties");
        return false;
    }
    std::string assetError;
    if (!McpValues::assetPathFromJson(project, given, rulesPath, assetError)) {
        error = valueProblem("tile_rules_missing", "tileset", assetError, "pass a project-relative .tilerules path");
        return false;
    }
    rules = TileRulesPool::get(rulesPath);
    if (!rules || !rules->data) {
        const std::string why = TileRulesPool::lastError(rulesPath);
        rules = nullptr;
        error = valueProblem("tile_rules_missing", "tileset", "can't load \"" + given + "\"" + (why.empty() ? std::string() : ": " + why),
                             "create it with edit_tile_rules (tool_groups: tilemaps), or pass an existing .tilerules");
        return false;
    }
    return true;
}

bool ValueEdit::cellSize(double& width, double& height) const {
    if (!rules) return false;
    const double ppu = (double)std::max(1, Engine::getPixelsPerUnit());
    for (const TileRuleLayer& layer : rules->data->layers) {
        const std::shared_ptr<const TilesetRuntime> tileset = layer.tileset.path.empty() ? nullptr : TilesetPool::get(layer.tileset.path);
        if (!tileset || !tileset->data) continue;
        width = tileset->data->tileWidth / ppu;
        height = tileset->data->tileHeight / ppu;
        return true;
    }
    return false;
}

const std::vector<TileValueDef>* ValueEdit::createdValues() const {
    return rules ? &rules->data->values : nullptr;
}

bool ValueEdit::commitCreate(Project* project, SceneProject* sceneProject, const Json& create, const TileGridSpec& spec, Entity& grid, Entity& values,
                             Problem& error) {
    tm::RuleTilemapRequest request;
    request.tileRules = rulesPath;
    if (valueKey(create, "name") && create["name"].is_string()) request.name = create["name"].get<std::string>();
    if (valueKey(create, "parent")) {
        std::string refError;
        request.parent = McpRefs::resolveEntity(sceneProject, create["parent"], refError);
        if (request.parent == NULL_ENTITY) {
            error = valueProblem("unknown_layer", "create.parent", refError, "give an existing GameObject as parent");
            return false;
        }
    }
    if (valueKey(create, "position")) {
        if (!McpValues::parseVector3(create["position"], request.position)) {
            error = valueProblem("invalid_value", "create.position", "position must be [x, y, z]", "pass three numbers");
            return false;
        }
        request.hasPosition = true;
    }
    request.layout = spec.layout;
    request.cellWidth = spec.cellWidth;
    request.cellHeight = spec.cellHeight;
    std::string kind, message;
    if (!tm::addRuleTilemap(project, sceneProject->id, request, made, kind, message)) {
        error = valueProblem(kind, kind == "layout_mismatch" ? "layout" : "tileset", message,
                             kind == "layout_mismatch" ? "use layout rectangle or isometric" : "check the .tilerules with edit_tile_rules check: true");
        return false;
    }
    grid = made.grid;
    values = made.values;
    return true;
}

void ValueEdit::clipToBounds(Scene* scene, Entity values, TileCells& cells, tm::BrushEdit& edit) {
    const TileLayerBounds bounds = tilemapvalues::layerBounds(scene, values);
    if (!bounds.bounded) return;
    for (const TileCellChange& change : edit.patch.changes()) {
        if (bounds.cells.contains(change.cell)) continue;
        edit.patch.setTerrainValue(cells, change.cell, change.oldTerrain);
        clipped++;
        if (written > 0) written--;
    }
}

// ---------------------------------------------------------------- the values op

Problem ValueEdit::tileOpOnValuesLayer(const std::string& kind, const std::string& layerName, const std::string& where) {
    return valueProblem("values_layer", where + ".op",
                        "\"" + layerName + "\" is a Values layer: it holds values (Tile Rules set, Rule Layer empty), not tiles or terrains, so " + kind + " is refused",
                        "use the values op: {\"op\": \"values\", \"at\": [0, 0], \"grid\": [\"##..\"], \"legend\": {\"#\": \"Solid\"}}; tiles are drawn by its Rule layers");
}

bool ValueEdit::runValues(Scene* scene, Entity layer, bool valuesLayer, const std::string& layerName, Entity valueSource, const std::vector<TileValueDef>* table,
                          TileCells& cells, const TileGridSpec& spec, const Json& op, const std::string& where, tm::BrushEdit& edit, Problem& error) {
    if (!valuesLayer) {
        const std::string source = valueSource != NULL_ENTITY && scene ? scene->getEntityName(valueSource) : std::string();
        error = valueProblem("values_layer", where + ".op",
                             "\"" + layerName + "\" is not a Values layer (" + (source.empty() ? "no Tile Rules" : "a Rule layer") + "): values are written on a Values layer",
                             source.empty() ? "paint tiles with paint, set or fill, or terrains with terrain; for values, create the tilemap from a .tilerules "
                                              "(edit_tilemap {create, tileset: \"<path>.tilerules\"})"
                                            : "write them on its Value Source: add \"layer\": \"" + source + "\" to the op");
        return false;
    }
    tm::ValueTarget target{cells, spec, layer != NULL_ENTITY ? tilemapvalues::layerBounds(scene, layer) : TileLayerBounds()};
    tm::ValueWriteCount count;
    const bool erase = valueKey(op, "erase") && op["erase"].is_boolean() && op["erase"].get<bool>();
    const auto write = [&](const std::vector<CellCoord>& list, int value) {
        if (list.empty()) return true;
        if (!tm::writeValueCells(target, list, value, edit, &count)) {
            error = edit.error;
            error.field = where + "." + (error.field.empty() ? std::string("value") : error.field);
            return false;
        }
        for (const CellCoord& cell : list) {
            if (!target.bounds.bounded || target.bounds.cells.contains(cell)) touched.merge(cell);
        }
        return true;
    };

    std::vector<std::string> lines;
    if (valueLines(op, lines)) {
        if (!valueKey(op, "legend") || !op["legend"].is_object()) {
            error = valueProblem("invalid_value", where + ".legend", "a values grid needs legend {\"char\": value name | number | null}", "add legend, e.g. {\"#\": \"Solid\"}");
            return false;
        }
        std::map<char, int> legend;
        for (auto it = op["legend"].begin(); it != op["legend"].end(); ++it) {
            if (it.key().size() != 1) {
                error = valueProblem("invalid_value", where + ".legend", "legend keys are single characters, not \"" + it.key() + "\"", "use single-character keys");
                return false;
            }
            int value = 0;
            if (!valueOfJson(table, it.value(), value, where + ".legend['" + it.key() + "']", error)) return false;
            legend[it.key()[0]] = value;
        }
        CellCoord at;
        if (valueKey(op, "at") && !valueCell(op["at"], at)) {
            error = valueProblem("invalid_value", where + ".at", "at must be [x, y]", "pass cell coordinates");
            return false;
        }
        const std::string blank = valueKey(op, "blank") && op["blank"].is_string() ? op["blank"].get<std::string>() : std::string("skip");
        const bool blankErases = blank == "erase";
        std::map<int, std::vector<CellCoord>> byValue;
        const int rows = (int)lines.size();
        for (int i = 0; i < rows; i++) {
            for (size_t j = 0; j < lines[(size_t)i].size(); j++) {
                const char ch = lines[(size_t)i][j];
                const CellCoord cell{at.x + (int32_t)j, at.y + (rows - 1 - i)};
                auto found = legend.find(ch);
                if (found == legend.end()) {
                    if (ch == '.' || ch == ' ') {
                        if (blankErases) byValue[TILE_VALUE_EMPTY].push_back(cell);
                        continue;
                    }
                    error = valueProblem("unknown_value", where + ".legend", std::string("character '") + ch + "' (line " + std::to_string(i + 1) + ") is not in the legend",
                                         "add it to legend; '.' and ' ' leave the cell alone (blank: \"erase\" empties them)");
                    return false;
                }
                byValue[erase ? TILE_VALUE_EMPTY : found->second].push_back(cell);
            }
        }
        for (const auto& [value, list] : byValue) {
            if (!write(list, value)) return false;
        }
    } else {
        int value = TILE_VALUE_EMPTY;
        if (!erase) {
            if (!valueKey(op, "value")) {
                error = valueProblem("invalid_value", where + ".value", "values needs grid + legend, or value (a name or number) with cells or from/to, or erase: true",
                                     "add value, e.g. \"value\": \"Solid\", \"from\": [0, 0], \"to\": [9, 0]");
                return false;
            }
            if (!valueOfJson(table, op["value"], value, where + ".value", error)) return false;
        }
        std::vector<CellCoord> list;
        if (valueKey(op, "cells")) {
            if (!op["cells"].is_array()) {
                error = valueProblem("invalid_value", where + ".cells", "cells must be [[x, y], ...]", "pass cell coordinates");
                return false;
            }
            for (const Json& item : op["cells"]) {
                CellCoord cell;
                if (!valueCell(item, cell)) {
                    error = valueProblem("invalid_value", where + ".cells", "each cell is [x, y]", "pass cell coordinates");
                    return false;
                }
                list.push_back(cell);
            }
        } else if (valueKey(op, "from")) {
            CellCoord from, to;
            if (!valueCell(op["from"], from) || (valueKey(op, "to") && !valueCell(op["to"], to))) {
                error = valueProblem("invalid_value", where + ".from", "from and to are [x, y] (inclusive)", "pass cell coordinates");
                return false;
            }
            if (!valueKey(op, "to")) to = from;
            if (!tm::boxCells(CellRect::of(from, to), list, error)) {
                error.field = where + ".from";
                return false;
            }
        } else {
            error = valueProblem("invalid_value", where, "values needs cells, from/to, or grid + legend", "add the cells");
            return false;
        }
        if (!write(list, value)) return false;
    }
    ran = true;
    clipped += count.clipped;
    written += count.written;
    return true;
}

void ValueEdit::report(Project* project, SceneProject* sceneProject, Entity valuesLayer, const TileCells& cells, const TileGridSpec& spec, bool preview,
                       Json& result) const {
    if (creating()) {
        result["tile_rules"] = McpValues::assetPathToJson(project, rulesPath);
        Json ruleLayers = Json::array();
        if (!preview) {
            for (Entity entity : made.ruleLayers) ruleLayers.push_back(McpRefs::entityJson(sceneProject, entity));
            result["collider"] = made.collider;
            for (const std::string& warning : made.warnings) result["warnings"].push_back(warning);
        } else {
            for (const TileRuleLayer& layer : rules->data->layers) ruleLayers.push_back(Json{{"id", nullptr}, {"name", layer.name}});
        }
        result["rule_layers"] = ruleLayers;
    }
    if (!ran) return;
    result["values_written"] = written;
    result["clipped_cells"] = clipped;
    if (clipped > 0) {
        result["warnings"].push_back("clipped_cells: " + std::to_string(clipped) +
                                     " cell(s) lie outside the Values layer's Level and were not written (R4): move or resize the Level to hold them");
    }
    if (touched.isEmpty()) return;

    // R127: a Rule layer reading these values that draws nothing on some of them
    std::vector<ValueGap> gaps;
    Scene* scene = sceneProject->scene;
    if (valuesLayer != NULL_ENTITY) {
        for (Entity entity : tm::ruleLayersReading(scene, valuesLayer)) {
            tm::RuleLayerSolve solve;
            tm::RuleLayerRefusal why;
            if (!tm::resolveRuleLayer(scene, entity, solve, why)) continue;
            addGap(gaps, scene->getEntityName(entity), McpRefs::entityJson(sceneProject, entity), tilerules::coverage(cells, solve.context(), touched, 0));
        }
    } else if (rules) {
        // a preview of a create: the asset's rule layers with their tilesets, as the commit would make them
        for (size_t i = 0; i < rules->data->layers.size(); i++) {
            const TileRuleLayer& layer = rules->data->layers[i];
            const std::shared_ptr<const TilesetRuntime> tileset = layer.tileset.path.empty() ? nullptr : TilesetPool::get(layer.tileset.path);
            if (!tileset || !tileset->data) continue;
            tilerules::SolveContext context{*rules->data, (int)i, *tileset->data};
            context.layout = spec.layout;
            context.opaque = std::span<const uint8_t>(tileset->opaque);
            addGap(gaps, layer.name, Json{{"id", nullptr}, {"name", layer.name}}, tilerules::coverage(cells, context, touched, 0));
        }
    }
    if (gaps.empty()) return;
    std::string next = result.contains("next") && result["next"].is_string() ? result["next"].get<std::string>() + " " : std::string();
    const ValueGap& first = gaps.front();
    for (const ValueGap& gap : gaps) {
        result["warnings"].push_back("no_tile_for_value: Rule layer \"" + gap.layer + "\" draws nothing on " + std::to_string(gap.cells) + " of the cells written");
    }
    const std::string entity = first.entity.contains("id") && first.entity["id"].is_number() ? std::to_string(first.entity["id"].get<int64_t>())
                                                                                            : "\"" + first.layer + "\"";
    next += "Rule layer \"" + first.layer + "\" draws nothing on " + std::to_string(first.cells) + " cell(s) of these values: edit_tile_rules {check: true, entity: " +
            entity + "} lists them and their values (tool_groups: tilemaps).";
    result["next"] = next;
}

// ---------------------------------------------------------------- get_tilemap

const char* layerKind(const TilemapLayerComponent& layer) {
    if (tilemapvalues::isValuesLayer(layer)) return "values";
    if (tilemapvalues::isRuleLayer(layer)) return "rules";
    return "tiles";
}

void describeLayer(Project* project, SceneProject* sceneProject, const TilemapLayerComponent& layer, Json& item) {
    item["kind"] = layerKind(layer);
    if (layer.tileRules.empty()) {
        if (layer.bakedTiles.isSet() && !layer.bakedTiles.read().empty()) item["baked_tiles"] = layer.bakedTiles.read().entryCount();
        return;
    }
    item["tile_rules"] = McpValues::assetPathToJson(project, layer.tileRules.path);
    if (tilemapvalues::isRuleLayer(layer)) {
        item["rule_layer"] = layer.ruleLayer;
        item["value_source"] = layer.valueSource != NULL_ENTITY && sceneProject->scene->isEntityCreated(layer.valueSource)
                                   ? McpRefs::entityJson(sceneProject, layer.valueSource) : Json(nullptr);
        if (!layer.enabledGroups.empty()) item["enabled_groups"] = layer.enabledGroups;
    } else {
        item["runtime_rules"] = layer.runtimeRules;
    }
}

Json valueGrid(const TileCells& cells, const TileValueTableRef& table, const CellRect& region, int maxCells) {
    Json out = {{"legend", Json::object()}};
    if (region.isEmpty()) {
        out["lines"] = Json::array();
        return out;
    }
    out["columns"] = {region.minX, region.maxX};
    out["rows"] = {region.minY, region.maxY};
    if (region.exceeds((int64_t)maxCells)) {
        out["lines_omitted"] = "The region is " + std::to_string(region.width()) + "x" + std::to_string(region.height()) +
                               " cells; raise max_cells or pass region to see it.";
        return out;
    }
    std::map<int, char> chars;
    std::set<char> used;
    const auto charFor = [&](int value) {
        auto it = chars.find(value);
        if (it != chars.end()) return it->second;
        const TileValueDef* def = table.find(value);
        char chosen = '?';
        if (def && !def->name.empty() && std::isalnum((unsigned char)def->name[0]) && !used.count(def->name[0])) {
            chosen = def->name[0];
        } else {
            for (const char* p = kValueGridChars; *p; p++) {
                if (!used.count(*p)) {
                    chosen = *p;
                    break;
                }
            }
        }
        chars[value] = chosen;
        used.insert(chosen);
        return chosen;
    };
    Json lines = Json::array();
    for (int64_t y = region.maxY; y >= region.minY; y--) {
        std::string line((size_t)region.width(), '.');
        for (int64_t x = region.minX; x <= region.maxX; x++) {
            const uint8_t value = cells.getTerrainValue(CellCoord{(int32_t)x, (int32_t)y});
            if (value != TILE_VALUE_EMPTY) line[(size_t)(x - region.minX)] = charFor(value);
        }
        lines.push_back(line);
    }
    Json legend = Json::object();
    for (const auto& [value, ch] : chars) {
        const TileValueDef* def = table.find(value);
        legend[std::string(1, ch)] = def ? def->name : "#" + std::to_string(value);
    }
    out["legend"] = legend;
    out["lines"] = lines;
    out["lines_note"] = "Values: top line is row " + std::to_string(region.maxY) + ", bottom line row " + std::to_string(region.minY) +
                        "; first character is column " + std::to_string(region.minX) + ". '.' is empty (0).";
    return out;
}

bool ruleOutput(Scene* scene, Entity layer, CellRect& region, RuleOutput& out, Problem& error) {
    tm::RuleLayerSolve solve;
    tm::RuleLayerRefusal why;
    if (!tm::resolveRuleLayer(scene, layer, solve, why)) {
        error = valueProblem(why.kind, "entity", why.message, why.fix);
        return false;
    }
    const TileCells& values = solve.valueCells();
    const tilerules::SolveContext context = solve.context();
    out.solved = tilerules::solveRegion(values, context);
    const TileCells& painted = solve.layerComponent->cells.read();
    if (region.isEmpty()) {
        region = out.solved;
        const CellRect used = painted.usedRect();
        if (!used.isEmpty()) {
            region.merge(CellCoord{used.minX, used.minY});
            region.merge(CellCoord{used.maxX, used.maxY});
        }
    }
    if (region.exceeds(MAX_TILE_REGION_CELLS)) {
        error = valueProblem("region_too_large", "region", "the region has " + std::to_string(region.area()) + " cells (limit " + std::to_string(MAX_TILE_REGION_CELLS) + ")",
                             "read a smaller region");
        return false;
    }
    out.entries = TileEntries(values.getChunkSize());
    if (!region.isEmpty()) tilerules::solve(values, context, region, out.entries);
    out.shown = painted;
    out.tileset = solve.tileset;
    // the text shows what is on top: a painted tile hides the generated ones (R26), else the first rule's
    for (const TileCellEntry& entry : out.entries.all()) {
        if (cellValueEmpty(out.shown.get(entry.cell))) out.shown.set(entry.cell, out.entries.at(entry.cell).front().value);
    }
    return true;
}

Json entriesJson(const TileEntries& entries, const CellRect& region, size_t limit, const TilesetData* tileset) {
    Json list = Json::array();
    if (region.isEmpty()) return list;
    for (const TileCellEntry& item : entries.all()) {
        if (!region.contains(item.cell)) continue;
        if (list.size() >= limit) break;
        const TileEntry& entry = item.entry;
        const int32_t tile = cellValueTile(entry.value);
        Json json = {{"cell", {item.cell.x, item.cell.y}}, {"tile", tile}, {"flags", cellValueFlags(entry.value) & (TILE_FLIP_X | TILE_FLIP_Y | TILE_TRANSPOSE)},
                     {"order", entry.order}};
        if (tileset) {
            if (const TileDef* def = tileset->findTile(tile)) json["name"] = tileset->tileName(*def);
        }
        if (entry.offsetX != 0 || entry.offsetY != 0) json["offset"] = {entry.offsetX, entry.offsetY};
        if (entry.alpha != 255) json["alpha"] = std::round(entry.alpha / 255.0 * 1000.0) / 1000.0;
        list.push_back(json);
    }
    return list;
}

Problem valuesImageError(Scene* scene, Entity values) {
    const std::vector<Entity> readers = tm::ruleLayersReading(scene, values);
    return valueProblem("values_layer", "image", "\"" + scene->getEntityName(values) + "\" is a Values layer: it draws nothing",
                        readers.empty() ? std::string("read its values with include_terrain")
                                        : "pass layer: \"" + scene->getEntityName(readers.front()) + "\" for the art its rules draw, or include_terrain for the values");
}

}  // namespace jasperengine::editor::mcp::tilemapvalueops
