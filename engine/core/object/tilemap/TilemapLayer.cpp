// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

#include "object/tilemap/TilemapLayer.h"

#include "component/GridComponent.h"
#include "component/MeshComponent.h"
#include "component/Transform.h"
#include "math/Matrix4.h"
#include "subsystem/TilemapSystem.h"
#include "tilemap/TerrainSolver.h"
#include "tilemap/TileRulesPool.h"

#include <algorithm>
#include <vector>

using namespace jasperengine;

TilesetHandle::TilesetHandle(std::shared_ptr<const TilesetRuntime> runtime): runtime(std::move(runtime)){
}

int32_t TilesetHandle::findTile(const std::string& name) const{
    return runtime ? runtime->data->findTileByName(name) : NO_TILE;
}

std::string TilesetHandle::getTileName(int32_t tile) const{
    if (!runtime)
        return std::string();
    const TileDef* def = runtime->data->findTile(tile);
    return def ? runtime->data->tileName(*def) : std::string();
}

int TilesetHandle::getTileCount() const{
    return runtime ? (int)runtime->data->tiles.size() : 0;
}

int TilesetHandle::getTerrainCount() const{
    return runtime ? runtime->data->terrainCount() : 0;
}

int TilesetHandle::findTerrain(const std::string& name) const{
    return runtime ? runtime->data->findTerrain(name) : NO_TERRAIN;
}

std::string TilesetHandle::getTerrainName(int terrain) const{
    if (!runtime)
        return std::string();
    const TerrainDef* def = runtime->data->terrain(terrain);
    return def ? def->name : std::string();
}

const TilePropertyValue* TilesetHandle::findProperty(int32_t tile, const std::string& name) const{
    if (!runtime)
        return nullptr;
    const TileDef* def = runtime->data->findTile(tile);
    if (!def)
        return nullptr;
    auto found = def->properties.find(name);
    if (found != def->properties.end())
        return &found->second;
    const PropertySchemaEntry* schema = runtime->data->findProperty(name);
    return schema ? &schema->defaultValue : nullptr;
}

int TilesetHandle::getNavArea(int32_t tile) const{
    if (!runtime)
        return -1;
    const TileDef* def = runtime->data->findTile(tile);
    return def ? def->navArea : -1;
}

TilemapLayer::TilemapLayer(Scene* scene): Mesh(scene){
    addComponent<TilemapLayerComponent>();
    // unlit, as a sprite (MeshComponent::receiveLights)
    getComponent<MeshComponent>().receiveLights = false;
}

TilemapLayer::TilemapLayer(Scene* scene, Entity entity): Mesh(scene, entity){
}

TilemapLayer::~TilemapLayer(){
}

TilemapLayer::TilemapLayer(const TilemapLayer& rhs): Mesh(rhs){
}

TilemapLayer& TilemapLayer::operator=(const TilemapLayer& rhs){
    Mesh::operator=(rhs);
    return *this;
}

TileCells& TilemapLayer::editCells(){
    TilemapLayerComponent& layer = getComponent<TilemapLayerComponent>();
    TileCells& cells = layer.cells.edit();
    if (cells.getChunkSize() != layer.chunkSize && TileCells::isValidChunkSize(layer.chunkSize))
        cells.setChunkSize(layer.chunkSize);
    return cells;
}

const TileCells& TilemapLayer::readCells() const{
    return getComponent<TilemapLayerComponent>().cells.read();
}

TileGridSpec TilemapLayer::gridSpec() const{
    return scene->getSystem<TilemapSystem>()->layerSpec(entity, getComponent<TilemapLayerComponent>());
}

TilesetHandle TilemapLayer::getTileset() const{
    const TilemapLayerComponent& layer = getComponent<TilemapLayerComponent>();
    return TilesetHandle(layer.tileset.empty() ? nullptr : TilesetPool::get(layer.tileset.path));
}

bool TilemapLayer::setCell(int x, int y, int tile, uint32_t flags){
    if (isValuesLayer())
        return false;
    editCells().setTile(CellCoord{x, y}, tile, flags);
    return true;
}

bool TilemapLayer::eraseCell(int x, int y){
    return setCell(x, y, NO_TILE);
}

int TilemapLayer::getTile(int x, int y, uint32_t* flags) const{
    return readCells().getTile(CellCoord{x, y}, flags);
}

bool TilemapLayer::fill(int x0, int y0, int x1, int y1, int tile, uint32_t flags){
    const CellRect rect = CellRect::of(CellCoord{x0, y0}, CellCoord{x1, y1});
    if (rect.exceeds(MAX_TILE_REGION_CELLS) || isValuesLayer())
        return false;
    TileCells& cells = editCells();
    for (int64_t y = rect.minY; y <= rect.maxY; y++){
        for (int64_t x = rect.minX; x <= rect.maxX; x++)
            cells.setTile(CellCoord{(int32_t)x, (int32_t)y}, tile, flags);
    }
    return true;
}

void TilemapLayer::clear(){
    TilemapLayerComponent& layer = getComponent<TilemapLayerComponent>();
    if (layer.cells.isSet())
        layer.cells.edit().clear();
}

CellRect TilemapLayer::getUsedRect() const{
    return readCells().usedRect();
}

Rect TilemapLayer::getUsedRectArea() const{
    const CellRect r = getUsedRect();
    return Rect((float)r.minX, (float)r.minY, (float)r.width(), (float)r.height());
}

int TilemapLayer::getCellCount() const{
    return (int)readCells().cellCount();
}

int TilemapLayer::getChunkCount() const{
    return (int)readCells().chunkCount();
}

CellCoord TilemapLayer::worldToCell(const Vector3& world) const{
    const TileGridSpec spec = gridSpec();
    const Vector3 local = getComponent<Transform>().modelMatrix.inverse() * world;
    const float xyz[3] = {local.x, local.y, local.z};
    return tilegrid::localToCell(spec, tilegrid::localToPlane(spec, xyz));
}

Vector3 TilemapLayer::cellToWorld(int x, int y) const{
    const TileGridSpec spec = gridSpec();
    float local[3];
    tilegrid::planeToLocal(spec, tilegrid::cellToLocal(spec, CellCoord{x, y}), local);
    return getComponent<Transform>().modelMatrix * Vector3(local[0], local[1], local[2]);
}

bool TilemapLayer::getCellAt(const Vector3& world, int& tile, CellCoord& cell) const{
    const TilemapLayerComponent& layer = getComponent<TilemapLayerComponent>();
    const TileGridSpec spec = gridSpec();
    const Vector3 local = getComponent<Transform>().modelMatrix.inverse() * world;
    const float xyz[3] = {local.x, local.y, local.z};
    // the tile drawn there: moved by the layer's tileAnchor and, on a dual grid, half a cell (R27)
    const TilePoint shift = tilegrid::tileShift(spec, layer.tileAnchor.x, layer.tileAnchor.y, layer.dualGrid);
    cell = tilegrid::shownCellAt(spec, tilegrid::localToPlane(spec, xyz), shift);
    tile = layer.cells.read().getTile(cell);
    if (tile == NO_TILE){
        // S106 R42: the top generated or baked tile anchored at the cell (the first in rule order)
        if (const TileEntries* entries = TilemapSystem::drawnEntries(layer)){
            const std::span<const TileEntry> anchored = entries->at(cell);
            if (!anchored.empty())
                tile = cellValueTile(anchored.front().value);
        }
    }
    return tile != NO_TILE;
}

namespace{

    bool makeTerrainContext(const TilemapLayer& layer, const TilemapLayerComponent& component, TerrainContext& context, TilesetHandle& keepAlive, std::string& error){
        keepAlive = layer.getTileset();
        if (!keepAlive.isValid()){
            error = "the layer has no Tileset (assign one to its tileset field)";
            return false;
        }
        context.tileset = keepAlive.data();
        context.grid = layer.gridSpec();
        context.dualGrid = component.dualGrid;
        context.seed = component.seed;
        return true;
    }

}

bool TilemapLayer::paintTerrain(const CellRect& rect, int terrainIndex, std::string& error){
    TilemapLayerComponent& layer = getComponent<TilemapLayerComponent>();
    if (tilemapvalues::isValuesLayer(layer)){
        error = tilemapvalues::valuesLayerError("a terrain write");
        return false;
    }
    if (rect.exceeds(MAX_TILE_REGION_CELLS)){
        error = "the rectangle has more than 1,000,000 cells";
        return false;
    }
    TerrainContext context;
    TilesetHandle keep;
    if (!makeTerrainContext(*this, layer, context, keep, error))
        return false;
    std::vector<CellCoord> cells;
    cells.reserve((size_t)rect.area());
    for (int64_t y = rect.minY; y <= rect.maxY; y++){
        for (int64_t x = rect.minX; x <= rect.maxX; x++)
            cells.push_back(CellCoord{(int32_t)x, (int32_t)y});
    }
    TileCellPatch patch;
    TerrainReport report;
    return terrain::paint(editCells(), context, cells, terrainIndex, patch, report, error);
}

int TilemapLayer::getTerrain(int x, int y) const{
    return readCells().getTerrain(CellCoord{x, y});
}

bool TilemapLayer::refreshAutotile(const CellRect& rect, std::string& error){
    TilemapLayerComponent& layer = getComponent<TilemapLayerComponent>();
    if (tilemapvalues::isValuesLayer(layer)){
        error = tilemapvalues::valuesLayerError("an autotile refresh");
        return false;
    }
    TerrainContext context;
    TilesetHandle keep;
    if (!makeTerrainContext(*this, layer, context, keep, error))
        return false;
    TileCellPatch patch;
    TerrainReport report;
    terrain::refresh(editCells(), context, rect, patch, report);
    return true;
}

// ---- S106 Values layers and Rule layers

bool TilemapLayer::isValuesLayer() const{
    return tilemapvalues::isValuesLayer(getComponent<TilemapLayerComponent>());
}

bool TilemapLayer::isRuleLayer() const{
    return tilemapvalues::isRuleLayer(getComponent<TilemapLayerComponent>());
}

bool TilemapLayer::setTileRules(const AssetRef& tileRules, std::string& error){
    TilemapLayerComponent& layer = getComponent<TilemapLayerComponent>();
    if (!tileRules.empty()){
        const std::string refusal = tilemapvalues::tileRulesRefusal(layer);
        if (!refusal.empty()){
            error = refusal;
            return false;
        }
    }
    layer.tileRules = tileRules;
    layer.needUpdate = true;
    return true;
}

int TilemapLayer::getValue(int x, int y) const{
    return tilemapvalues::readValue(scene, entity, CellCoord{x, y});
}

bool TilemapLayer::setValue(int x, int y, int value, std::string& error, TileValueWrite* result){
    return fillValue(x, y, x, y, value, error, result);
}

bool TilemapLayer::fillValue(int x0, int y0, int x1, int y1, int value, std::string& error, TileValueWrite* result){
    TileValueWrite write;
    const bool ok = tilemapvalues::writeValues(scene, entity, CellRect::of(CellCoord{x0, y0}, CellCoord{x1, y1}), value, write, error);
    if (result)
        *result = write;
    return ok;
}

TileValueTableRef TilemapLayer::getValueTable() const{
    return tilemapvalues::tableOf(getComponent<TilemapLayerComponent>());
}

std::string TilemapLayer::getValueName(int value) const{
    const TileValueTableRef table = getValueTable();
    const TileValueDef* def = table.find(value);
    return def ? def->name : std::string();
}

int TilemapLayer::findValue(const std::string& name) const{
    return getValueTable().findByName(name);
}

bool TilemapLayer::findValueCells(const CellRect& rect, int value, std::vector<CellCoord>& out) const{
    out.clear();
    if (rect.isEmpty())
        return true;
    if (rect.exceeds(MAX_TILE_REGION_CELLS))
        return false;
    const TileLayerBounds bounds = tilemapvalues::layerBounds(scene, entity);
    readCells().forEachCell(rect, [&](CellCoord cell, uint32_t, uint8_t stored){
        if (stored == (uint8_t)value && value != TILE_VALUE_EMPTY && (!bounds.bounded || bounds.cells.contains(cell)))
            out.push_back(cell);
    });
    return true;
}

CellRect TilemapLayer::getValueUsedRect() const{
    CellRect used;
    const TileLayerBounds bounds = tilemapvalues::layerBounds(scene, entity);
    readCells().forEachUsed([&](CellCoord cell, uint32_t, uint8_t stored){
        if (stored != 0 && (!bounds.bounded || bounds.cells.contains(cell)))
            used.merge(cell);
    });
    return used;
}

bool TilemapLayer::setRuleGroupEnabled(const std::string& group, bool enabled, std::string& error){
    TilemapLayerComponent& layer = getComponent<TilemapLayerComponent>();
    if (!tilemapvalues::isRuleLayer(layer)){
        error = "this is not a Rule layer (a Tilemap Layer with Tile Rules and a Rule Layer)";
        return false;
    }
    std::shared_ptr<TilemapSystem> system = scene->getSystem<TilemapSystem>();
    if (!system->rulesLive(layer)){
        error = "its Value Source's Runtime Rules is off, so its Tile Rules are not part of the game: turn on Runtime Rules on the Values layer";
        return false;
    }
    std::shared_ptr<const TileRulesRuntime> rules = TileRulesPool::get(layer.tileRules);
    if (!rules || !rules->data){
        error = "its Tile Rules '" + layer.tileRules.path + "' did not load";
        return false;
    }
    const int ruleLayer = rules->data->findLayer(layer.ruleLayer);
    if (ruleLayer < 0){
        error = "unknown_rule_layer: '" + layer.ruleLayer + "' is not a rule layer of '" + layer.tileRules.path + "'";
        return false;
    }
    const int index = rules->data->findGroup(ruleLayer, group);
    if (index < 0){
        error = "unknown_group: '" + group + "' is not a group of the rule layer '" + layer.ruleLayer + "'";
        return false;
    }
    if (!rules->data->layers[(size_t)ruleLayer].groups[(size_t)index].optional){
        error = "the group '" + group + "' is not optional: it applies on every Rule layer of '" + layer.ruleLayer + "' (make it optional in the Tile Rules)";
        return false;
    }
    auto found = std::find(layer.enabledGroups.begin(), layer.enabledGroups.end(), group);
    if (enabled && found == layer.enabledGroups.end())
        layer.enabledGroups.push_back(group);
    else if (!enabled && found != layer.enabledGroups.end())
        layer.enabledGroups.erase(found);
    return true;
}

bool TilemapLayer::refreshRules(std::string& error){
    return scene->getSystem<TilemapSystem>()->refreshRuleLayer(entity, nullptr, error);
}

bool TilemapLayer::refreshRules(const CellRect& rect, std::string& error){
    if (rect.exceeds(MAX_TILE_REGION_CELLS)){
        error = "region_too_large: the rectangle has more than 1,000,000 cells";
        return false;
    }
    return scene->getSystem<TilemapSystem>()->refreshRuleLayer(entity, &rect, error);
}

std::vector<TileEntry> TilemapLayer::getGeneratedTiles(int x, int y) const{
    const TileEntries* entries = TilemapSystem::drawnEntries(getComponent<TilemapLayerComponent>());
    if (!entries)
        return {};
    const std::span<const TileEntry> anchored = entries->at(CellCoord{x, y});
    return std::vector<TileEntry>(anchored.begin(), anchored.end());
}
