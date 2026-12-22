// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

#include "tilemap/TileLayerList.h"

#include "Project.h"
#include "command/CommandHandle.h"
#include "command/CommandHistory.h"
#include "command/type/MultiPropertyCmd.h"
#include "component/GridComponent.h"
#include "component/ObjectLayerComponent.h"
#include "component/TilemapLayerComponent.h"
#include "external/IconsFontAwesome6.h"
#include "sceneview/SceneViewVisibility.h"
#include "subsystem/TilemapSystem.h"
#include "subsystem/TilemapValues.h"
#include "tilemap/TileCells.h"
#include "tilemap/TilemapMeshAccess.h"

#include <algorithm>
#include <numeric>

using namespace jasperengine;
using namespace jasperengine::editor;

namespace jasperengine::editor::tilemap {

void forEachLayer(Scene* scene, const std::function<void(Entity, TileLayerKind)>& visit) {
    if (!scene) return;
    auto layers = scene->getComponentArray<TilemapLayerComponent>();
    for (size_t i = 0; i < layers->size(); i++) {
        const TilemapLayerComponent& layer = layers->getComponentFromIndex(i);
        const TileLayerKind kind = tilemapvalues::isValuesLayer(layer) ? TileLayerKind::Values
                                 : tilemapvalues::isRuleLayer(layer) ? TileLayerKind::Rules : TileLayerKind::Tiles;
        visit(layers->getEntity(i), kind);
    }
    // after the tile layers: with no Order in Layer of their own, an Object Layer's row sits above
    // the tile layers of its order
    auto objects = scene->getComponentArray<ObjectLayerComponent>();
    for (size_t i = 0; i < objects->size(); i++) visit(objects->getEntity(i), TileLayerKind::Objects);
}

bool layerKindOf(Scene* scene, Entity entity, TileLayerKind& kind) {
    if (!scene || !scene->isEntityCreated(entity)) return false;
    bool found = false;
    forEachLayer(scene, [&](Entity layer, TileLayerKind layerKind) {
        if (found || layer != entity) return;
        kind = layerKind;
        found = true;
    });
    return found;
}

const char* kindIcon(TileLayerKind kind) {
    switch (kind) {
        case TileLayerKind::Tiles: return ICON_FA_TABLE_CELLS;
        case TileLayerKind::Values: return ICON_FA_TABLE_CELLS_LARGE;
        case TileLayerKind::Rules: return ICON_FA_WAND_MAGIC_SPARKLES;
        case TileLayerKind::Objects: return ICON_FA_CUBES;
    }
    return ICON_FA_TABLE_CELLS;
}

const char* kindName(TileLayerKind kind) {
    switch (kind) {
        case TileLayerKind::Tiles: return "Tile layer";
        case TileLayerKind::Values: return "Values layer";
        case TileLayerKind::Rules: return "Rule layer";
        case TileLayerKind::Objects: return "Object Layer";
    }
    return "Tile layer";
}

std::vector<TileLayerRow> gridLayerRows(const SceneProject& sceneProject, Entity grid) {
    std::vector<TileLayerRow> rows;
    Scene* scene = sceneProject.scene;
    if (!scene) return rows;
    auto system = scene->getSystem<TilemapSystem>();
    std::vector<TileLayerRow> stored;
    std::vector<int32_t> orders;
    forEachLayer(scene, [&](Entity entity, TileLayerKind kind) {
        if (!system || system->findGrid(entity) != grid) return;
        TileLayerRow row;
        row.entity = entity;
        row.kind = kind;
        row.name = scene->getEntityName(entity);
        row.order = tilemapmesh::sortingOrder(scene, entity);
        row.hidden = sceneview::isHidden(sceneProject, entity);
        row.locked = sceneview::isPickLocked(sceneProject, entity);
        orders.push_back(row.order);
        stored.push_back(std::move(row));
    });
    for (size_t index : topFirst(orders)) rows.push_back(std::move(stored[index]));
    return rows;
}

std::vector<size_t> topFirst(std::span<const int32_t> orders) {
    std::vector<size_t> indices(orders.size());
    std::iota(indices.begin(), indices.end(), size_t{0});
    std::sort(indices.begin(), indices.end(), [&](size_t a, size_t b) {
        if (orders[a] != orders[b]) return orders[a] > orders[b];
        return a > b;
    });
    return indices;
}

std::vector<int32_t> reorderedOrders(std::span<const int32_t> ordersBottomFirst, size_t from, size_t to) {
    std::vector<int32_t> result(ordersBottomFirst.begin(), ordersBottomFirst.end());
    if (from >= result.size() || to >= result.size() || result.empty()) return result;
    std::vector<size_t> positions(result.size());
    std::iota(positions.begin(), positions.end(), size_t{0});
    const size_t moved = positions[from];
    positions.erase(positions.begin() + (std::ptrdiff_t)from);
    positions.insert(positions.begin() + (std::ptrdiff_t)to, moved);
    int32_t order = *std::min_element(ordersBottomFirst.begin(), ordersBottomFirst.end());
    for (size_t place = 0; place < positions.size(); place++, order++) result[positions[place]] = order;
    return result;
}

bool reorderLayers(Project* project, uint32_t sceneId, const std::vector<TileLayerRow>& rowsTopFirst, Entity moved, Entity target) {
    SceneProject* sceneProject = project ? project->getScene(sceneId) : nullptr;
    if (!sceneProject || !sceneProject->scene || moved == target) return false;
    std::vector<Entity> bottomFirst;
    std::vector<int32_t> orders;
    for (auto it = rowsTopFirst.rbegin(); it != rowsTopFirst.rend(); ++it) {
        bottomFirst.push_back(it->entity);
        orders.push_back(it->order);
    }
    const auto from = std::find(bottomFirst.begin(), bottomFirst.end(), moved);
    const auto to = std::find(bottomFirst.begin(), bottomFirst.end(), target);
    if (from == bottomFirst.end() || to == bottomFirst.end()) return false;
    const std::vector<int32_t> next = reorderedOrders(orders, (size_t)(from - bottomFirst.begin()), (size_t)(to - bottomFirst.begin()));
    auto* properties = new MultiPropertyCmd();
    for (size_t i = 0; i < bottomFirst.size(); i++) {
        // a layer without a Mesh has no Order in Layer to write
        if (next[i] == orders[i] || !tilemapmesh::hasMesh(sceneProject->scene, bottomFirst[i])) continue;
        properties->addPropertyCmd<int>(project, sceneId, bottomFirst[i], ComponentType::MeshComponent, "sortingOrder", next[i]);
    }
    if (properties->empty()) {
        delete properties;
        return false;
    }
    CommandHistory* history = CommandHandle::get(sceneId);
    const size_t mark = history->mark();
    history->addCommandNoMerge(properties);
    history->groupSince(mark, "Reorder Tilemap Layers");
    return true;
}

void showOnly(SceneProject& sceneProject, const std::vector<TileLayerRow>& rows, Entity shown) {
    for (const TileLayerRow& row : rows) {
        const bool hide = row.entity != shown;
        if (sceneview::isHidden(sceneProject, row.entity) != hide) sceneview::setHidden(sceneProject, row.entity, hide, true);
    }
}

int topmostPickable(std::span<const LayerProbe> layersTopFirst) {
    for (size_t i = 0; i < layersTopFirst.size(); i++) {
        const LayerProbe& probe = layersTopFirst[i];
        if (!probe.hidden && !probe.locked && probe.occupied) return (int)i;
    }
    return -1;
}

bool cellOccupied(const TileCells& cells, CellCoord logical, CellCoord display) {
    return cells.getTile(display) != NO_TILE || cells.getTerrain(logical) != NO_TERRAIN;
}

bool selectionTakesToolKeys(const Project& project) {
    const SceneProject* sceneProject = project.getSelectedScene();
    if (!sceneProject || !sceneProject->scene) return false;
    for (Entity entity : project.getSelectedEntities(sceneProject->id)) {
        TileLayerKind kind;
        if (sceneProject->scene->findComponent<GridComponent>(entity) || layerKindOf(sceneProject->scene, entity, kind)) return true;
    }
    return false;
}

}  // namespace jasperengine::editor::tilemap
