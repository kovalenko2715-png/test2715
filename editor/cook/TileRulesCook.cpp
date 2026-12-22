// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

#include "TileRulesCook.h"

#include "Scene.h"
#include "component/GridComponent.h"
#include "component/TilemapLayerComponent.h"
#include "level/LevelQueries.h"
#include "players/ModuleUsage.h"
#include "subsystem/TilemapValues.h"
#include "tilemap/TileRuleSolver.h"
#include "tilemap/TileRulesPool.h"
#include "tilemap/TilesetPool.h"

#include <memory>
#include <vector>

using namespace jasperengine;
using namespace jasperengine::editor;

namespace {

    // the nearest Grid on the GameObject or above (TilemapSystem::findGrid, without a system)
    Entity cookGridOf(Scene* scene, Entity entity) {
        Entity current = entity;
        while (current != NULL_ENTITY) {
            if (scene->findComponent<GridComponent>(current)) return current;
            current = levels::parentOf(scene, current);
        }
        return NULL_ENTITY;
    }

}

bool editor::cook::cookTilemapLayer(Scene* scene, Entity entity, TilemapLayerComponent& copy, std::string& warning) {
    if (copy.tileRules.empty() || !scene) return true;
    std::shared_ptr<const TileRulesRuntime> rules = TileRulesPool::get(copy.tileRules);
    if (!rules || !rules->data) {
        warning = "its Tile Rules '" + copy.tileRules.path + "' did not load";
        return false;
    }
    if (tilemapvalues::isValuesLayer(copy)) {
        copy.valueTable = TileValueTable::of(*rules->data);
        return true;
    }

    // a Rule layer: its whole output, as the editor shows it (R33, R34)
    const TilemapLayerComponent* source = copy.valueSource != NULL_ENTITY ? scene->findComponent<TilemapLayerComponent>(copy.valueSource) : nullptr;
    if (!source || !tilemapvalues::isValuesLayer(*source)) {
        warning = "its Value Source is not a Values layer";
        return false;
    }
    const Entity grid = cookGridOf(scene, entity);
    if (grid != cookGridOf(scene, copy.valueSource)) {
        warning = "its Value Source is under another Grid";
        return false;
    }
    const TileGridLayout layout = grid != NULL_ENTITY ? scene->getComponent<GridComponent>(grid).layout : TileGridLayout::Rectangle;
    if (!tilerules::supportsLayout(layout)) {
        warning = "layout_mismatch: Tile Rules need a Rectangle or Isometric Grid";
        return false;
    }
    const int ruleLayer = rules->data->findLayer(copy.ruleLayer);
    if (ruleLayer < 0) {
        warning = "unknown_rule_layer: '" + copy.ruleLayer + "' is not a rule layer of '" + copy.tileRules.path + "'";
        return false;
    }
    std::shared_ptr<const TilesetRuntime> tileset = copy.tileset.empty() ? nullptr : TilesetPool::get(copy.tileset.path);
    if (!tileset || !tileset->data) {
        warning = "its tileset '" + copy.tileset.path + "' did not load";
        return false;
    }
    const TileLayerBounds bounds = tilemapvalues::layerBounds(scene, copy.valueSource);
    tilerules::SolveContext context{*rules->data, ruleLayer, *tileset->data};
    context.seed = copy.seed;
    context.enabledGroups = std::span<const std::string>(copy.enabledGroups);
    context.bounds = bounds.cells;
    context.bounded = bounds.bounded;
    context.layout = layout;
    context.opaque = std::span<const uint8_t>(tileset->opaque);
    const TileCells& values = source->cells.read();
    const CellRect region = tilerules::solveRegion(values, context);
    std::vector<TileCellEntry> solved;
    if (!region.isEmpty() && !tilerules::solveEntries(values, context, region, solved)) {
        warning = "its rules could not be solved";
        return false;
    }
    auto entries = std::make_shared<TileEntries>(TileCells::isValidChunkSize(copy.chunkSize) ? copy.chunkSize : TileCells::DEFAULT_CHUNK_SIZE);
    if (!region.isEmpty()) entries->replaceRect(region, solved);
    copy.bakedTiles = TileEntriesRef(std::move(entries));
    return true;
}

std::set<std::string> editor::cook::tileRulesShippedAtRuntime(const ModuleScan& scan) {
    std::set<std::string> shipped;
    for (const ModuleContent& content : scan.contents) {
        if (!content.registry) continue;
        for (Entity entity : content.entities) {
            if (!content.registry->isEntityCreated(entity)) continue;
            const TilemapLayerComponent* layer = content.registry->findComponent<TilemapLayerComponent>(entity);
            if (!layer || layer->tileRules.empty()) continue;
            const TilemapLayerComponent* values = layer;
            if (tilemapvalues::isRuleLayer(*layer))
                values = layer->valueSource != NULL_ENTITY && content.registry->isEntityCreated(layer->valueSource)
                             ? content.registry->findComponent<TilemapLayerComponent>(layer->valueSource)
                             : nullptr;
            if (values && tilemapvalues::isValuesLayer(*values) && values->runtimeRules) shipped.insert(TileRulesPool::pathOf(layer->tileRules));
        }
    }
    return shipped;
}
