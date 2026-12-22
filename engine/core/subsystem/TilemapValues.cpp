// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

#include "subsystem/TilemapValues.h"

#include "Log.h"
#include "Scene.h"
#include "component/TilemapLayerComponent.h"
#include "level/LevelQueries.h"
#include "subsystem/TilemapSystem.h"
#include "tilemap/TileRulesPool.h"

#include <algorithm>

using namespace jasperengine;

namespace{

    TileLayerBoundsProvider& tileBoundsProvider(){
        static TileLayerBoundsProvider provider;
        return provider;
    }

    // the rectangle's part inside the bounds (empty when none)
    CellRect tileValuesClip(const CellRect& rect, const TileLayerBounds& bounds){
        if (!bounds.bounded)
            return rect;
        CellRect out;
        out.minX = std::max(rect.minX, bounds.cells.minX);
        out.minY = std::max(rect.minY, bounds.cells.minY);
        out.maxX = std::min(rect.maxX, bounds.cells.maxX);
        out.maxY = std::min(rect.maxY, bounds.cells.maxY);
        return out;
    }

}

const TileValueDef* TileValueTableRef::find(int value) const{
    if (!values)
        return nullptr;
    for (const TileValueDef& def : *values){
        if (def.value == value)
            return &def;
    }
    return nullptr;
}

int TileValueTableRef::findByName(std::string_view name) const{
    if (!values)
        return 0;
    for (const TileValueDef& def : *values){
        if (def.name == name)
            return def.value;
    }
    return 0;
}

bool tilemapvalues::isValuesLayer(const TilemapLayerComponent& layer){
    return !layer.tileRules.empty() && layer.ruleLayer.empty();
}

bool tilemapvalues::isRuleLayer(const TilemapLayerComponent& layer){
    return !layer.tileRules.empty() && !layer.ruleLayer.empty();
}

TileLayerBounds tilemapvalues::layerBounds(Scene* scene, Entity layer){
    if (tileBoundsProvider())
        return tileBoundsProvider()(scene, layer);
    // R4, R55, R66: under a Level, the cells of the layer's Grid whose centre lies inside the
    // Level's rectangle (read now: a moved or resized Level moves them, R59); without a Level,
    // or a layer without a Grid, unbounded as S50 R4 made every layer
    if (!scene)
        return TileLayerBounds();
    const Entity level = levels::levelOf(scene, layer);
    if (level == NULL_ENTITY)
        return TileLayerBounds();
    std::shared_ptr<TilemapSystem> system = scene->findSystem<TilemapSystem>();
    const Entity grid = system ? system->findGrid(layer) : NULL_ENTITY;
    if (grid == NULL_ENTITY)
        return TileLayerBounds();
    return TileLayerBounds{true, levels::cellRect(scene, level, grid)};
}

void tilemapvalues::setBoundsProvider(TileLayerBoundsProvider provider){
    tileBoundsProvider() = std::move(provider);
}

TileValueTableRef tilemapvalues::tableOf(const TilemapLayerComponent& layer){
    TileValueTableRef table;
    if (layer.valueTable.isSet()){
        table.values = &layer.valueTable.values;
        return table;
    }
    if (layer.tileRules.empty())
        return table;
    // the system's copy when it holds one (no pool lookup), else the pool's
    if (layer.state && layer.state->valueRules && layer.state->valueRulesPoolRevision == TileRulesPool::revision())
        table.rules = layer.state->valueRules;
    else
        table.rules = TileRulesPool::get(layer.tileRules);
    if (table.rules && table.rules->data)
        table.values = &table.rules->data->values;
    return table;
}

std::string tilemapvalues::valuesLayerError(std::string_view what){
    return "values_layer: " + std::string(what) +
           " refused: this is a Values layer (Tile Rules set, Rule Layer empty), which holds values, not tiles or terrains. "
           "Write values (setValue, fillValue), or paint on a Rule layer or a layer without Tile Rules";
}

std::string tilemapvalues::tileRulesRefusal(const TilemapLayerComponent& layer){
    if (!layer.tileRules.empty() || !layer.cells.read().hasTerrain())
        return std::string();
    return "the layer's terrain plane holds terrains, and a layer with Tile Rules reads it as values (R134): "
           "clear the terrain or use a new layer";
}

int tilemapvalues::valueByName(const TileValueTableRef& table, std::string_view name, std::string& error){
    const int value = table.findByName(name);
    if (value != 0)
        return value;
    if (!table.known()){
        error = "unknown_value: \"" + std::string(name) + "\": the layer's Tile Rules did not load, so its value names are unknown (write the value's number)";
    }else{
        std::string names;
        for (const TileValueDef& def : *table.values)
            names += (names.empty() ? "" : ", ") + def.name;
        error = "unknown_value: \"" + std::string(name) + "\" is not a value of the layer's Tile Rules (its values: " + (names.empty() ? "none" : names) + ")";
    }
    return 0;
}

bool tilemapvalues::writeValues(Scene* scene, Entity entity, const CellRect& rect, int value, TileValueWrite& result, std::string& error){
    result = TileValueWrite();
    TilemapLayerComponent* layer = scene ? scene->findComponent<TilemapLayerComponent>(entity) : nullptr;
    if (!layer){
        error = "the GameObject has no Tilemap Layer";
        return false;
    }
    if (!isValuesLayer(*layer)){
        error = isRuleLayer(*layer) ? "this is a Rule layer, whose tiles come from its Value Source: write the values on that Values layer"
                                    : "this layer has no Tile Rules, so it holds tiles and terrains: write tiles (setCell) or terrains (setTerrain), "
                                      "or set Tile Rules (and no Rule Layer) on a layer to make it a Values layer";
        return false;
    }
    if (rect.isEmpty())
        return true;
    if (rect.exceeds(MAX_TILE_REGION_CELLS)){
        error = "region_too_large: the rectangle covers " + std::to_string(rect.width()) + " x " + std::to_string(rect.height()) +
                " cells, past the limit of 1,000,000 (fill smaller rectangles)";
        return false;
    }
    if (value < TILE_VALUE_EMPTY || value > MAX_TILE_VALUE){
        error = "unknown_value: " + std::to_string(value) + " is outside 0 (erase) to 254";
        return false;
    }
    if (value != TILE_VALUE_EMPTY){
        const TileValueTableRef table = tableOf(*layer);
        if (table.known() && !table.find(value)){
            error = "unknown_value: " + std::to_string(value) + " is not a value of the layer's Tile Rules";
            return false;
        }
    }

    // R4: only the cells inside the bounds are written
    const TileLayerBounds bounds = layerBounds(scene, entity);
    const CellRect inside = tileValuesClip(rect, bounds);
    result.clipped = (uint64_t)(rect.area() - inside.area());
    if (inside.isEmpty())
        return true;

    TileCells& cells = layer->cells.edit();
    if (cells.getChunkSize() != layer->chunkSize && TileCells::isValidChunkSize(layer->chunkSize))
        cells.setChunkSize(layer->chunkSize);
    if (!layer->state)
        layer->state = std::make_shared<TilemapLayerState>();
    TilemapLayerState& state = *layer->state;
    const uint64_t before = cells.getRevision();
    for (int64_t y = inside.minY; y <= inside.maxY; y++){
        for (int64_t x = inside.minX; x <= inside.maxX; x++)
            cells.setTerrainValue(CellCoord{(int32_t)x, (int32_t)y}, (uint8_t)value);
    }
    result.written = (uint64_t)inside.area();
    if (cells.getRevision() == before)
        return true;    // every cell held the value already
    // R88: the TilemapSystem re-solves exactly these rectangles while no other write came between
    if (state.valueEdits.empty() || state.valueEditsStore != &cells || state.valueEditsTo != before){
        state.valueEdits.clear();
        state.valueEditsFrom = before;
        state.valueEditsStore = &cells;
    }
    state.valueEdits.push_back(inside);
    state.valueEditsTo = cells.getRevision();

    // R9: in a game, a Values layer whose Rule layers only re-solve with Runtime Rules on
    std::shared_ptr<TilemapSystem> system = scene->findSystem<TilemapSystem>();
    if (system && !system->isEditMode() && !layer->runtimeRules && !state.runtimeRulesWarned){
        bool read = false;
        auto layers = scene->getComponentArray<TilemapLayerComponent>();
        for (size_t i = 0; i < layers->size() && !read; i++){
            const TilemapLayerComponent& other = layers->getComponentFromIndex(i);
            read = isRuleLayer(other) && other.valueSource == entity;
        }
        if (read){
            state.runtimeRulesWarned = true;
            Log::warn("Tilemap Layer '%s': values changed in Play, but its Rule layers keep their tiles because Runtime Rules is off. "
                      "Turn on Runtime Rules on this Values layer to re-tile in Play (its .tilerules then ships with the game).",
                      scene->getEntityName(entity).c_str());
        }
    }
    return true;
}

int tilemapvalues::readValue(Scene* scene, Entity entity, CellCoord cell){
    const TilemapLayerComponent* layer = scene ? scene->findComponent<TilemapLayerComponent>(entity) : nullptr;
    if (!layer)
        return TILE_VALUE_EMPTY;
    const TileLayerBounds bounds = layerBounds(scene, entity);
    if (bounds.bounded && !bounds.cells.contains(cell))
        return TILE_VALUE_EMPTY;
    return layer->cells.read().getTerrainValue(cell);
}
