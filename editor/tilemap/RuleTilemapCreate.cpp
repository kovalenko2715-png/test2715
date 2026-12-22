// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

#include "tilemap/RuleTilemapCreate.h"

#include "Engine.h"
#include "Project.h"
#include "command/CommandHandle.h"
#include "command/CommandHistory.h"
#include "command/type/AddComponentCmd.h"
#include "command/type/CreateEntityCmd.h"
#include "command/type/MultiPropertyCmd.h"
#include "command/type/PropertyCmd.h"
#include "command/type/WriteFilesCmd.h"
#include "component/TilemapCollider2DComponent.h"
#include "math/Vector2.h"
#include "tilemap/TileRuleSolver.h"
#include "tilemap/TileRulesEdit.h"
#include "tilemap/TileRulesPool.h"
#include "tilemap/TilesetPool.h"
#include "util/FileUtils.h"
#include "util/ProjectFileWrites.h"

#include <algorithm>
#include <filesystem>

namespace jasperengine::editor::tilemap {

std::shared_ptr<const TileRulesData> ruleTilemapAsset(const RuleTilemapRequest& request, std::string& error) {
    if (request.document) return request.document;
    const std::shared_ptr<const TileRulesRuntime> runtime = TileRulesPool::get(request.tileRules);
    if (!runtime || !runtime->data) {
        const std::string why = TileRulesPool::lastError(request.tileRules);
        error = "can't load the Tile Rules \"" + request.tileRules + "\"" + (why.empty() ? std::string() : ": " + why) +
                ": create it with edit_tile_rules (or Assets > Create > 2D > Tile Rules), or pass an existing .tilerules";
        return nullptr;
    }
    return runtime->data;
}

bool addRuleTilemap(Project* project, uint32_t sceneId, const RuleTilemapRequest& request, RuleTilemapResult& result, std::string& kind, std::string& error) {
    result = RuleTilemapResult();
    SceneProject* sceneProject = project ? project->getScene(sceneId) : nullptr;
    if (!sceneProject || !sceneProject->scene) {
        kind = "invalid_value";
        error = "the scene is not open";
        return false;
    }
    const std::shared_ptr<const TileRulesData> data = ruleTilemapAsset(request, error);
    if (!data) {
        kind = "tile_rules_missing";
        return false;
    }
    if (!data->layers.empty() && !tilerules::supportsLayout(request.layout)) {
        kind = "layout_mismatch";
        error = "Tile Rules need a Rectangle or Isometric Grid, where a square pattern has one meaning (R17): use layout rectangle or isometric";
        return false;
    }

    CommandHistory* history = CommandHandle::get(sceneId);
    const size_t mark = history->mark();
    const auto rollback = [&]() {
        while (history->position() > mark && history->canUndo() && history->undo()) {}
        history->freeRedo();
    };
    const auto add = [&](Command* command, const char* what) {
        if (history->addCommandNoMerge(command)) return true;
        kind = "invalid_value";
        error = std::string("the editor could not ") + what + ": check the project's files, then try again";
        rollback();
        return false;
    };

    // a new asset: written in this step, as Create Tilemap writes a new tileset
    if (request.document) {
        const std::filesystem::path absolute = project->resolveAssetPath(request.tileRules);
        WriteFilesCmd::Item item = tileRulesFileItem(project, absolute, *request.document);
        auto written = std::make_shared<TileRulesData>();
        std::vector<TilesetProblem> problems;
        if (!tilerules::parse(item.content, *written, problems)) *written = *request.document;
        auto write = std::make_unique<WriteFilesCmd>(std::vector<WriteFilesCmd::Item>{std::move(item)}, [project](const std::vector<std::filesystem::path>& changed) {
            ProjectFileWrites::filesWritten(project, changed);
            for (const std::filesystem::path& path : changed) TileRulesPool::invalidate(project->normalizeToAssetsRelative(path).generic_string());
        });
        write->setName("Create Tile Rules " + FileUtils::pathToUtf8(absolute.filename()));
        if (!add(write.release(), "write the Tile Rules file")) return false;
        TileRulesPool::set(request.tileRules, written);
    }

    // the Grid: the cell of the first rule layer's tileset unless given
    const double ppu = (double)std::max(1, Engine::getPixelsPerUnit());
    double cellWidth = request.cellWidth, cellHeight = request.cellHeight;
    if (cellWidth <= 0.0 || cellHeight <= 0.0) {
        cellWidth = cellHeight = 16.0 / ppu;
        for (const TileRuleLayer& layer : data->layers) {
            const std::shared_ptr<const TilesetRuntime> tileset = layer.tileset.path.empty() ? nullptr : TilesetPool::get(layer.tileset.path);
            if (!tileset || !tileset->data) continue;
            cellWidth = tileset->data->tileWidth / ppu;
            cellHeight = tileset->data->tileHeight / ppu;
            break;
        }
    }
    auto* gridCmd = new CreateEntityCmd(project, sceneId, request.name, EntityCreationType::TILEMAP_GRID, request.parent, false);
    if (request.hasPosition) gridCmd->addProperty<Vector3>(ComponentType::Transform, "position", request.position);
    if (!add(gridCmd, "create the Grid")) return false;
    result.grid = gridCmd->getEntity();
    auto* gridProps = new MultiPropertyCmd();
    gridProps->addPropertyCmd<TileGridLayout>(project, sceneId, result.grid, ComponentType::GridComponent, "layout", request.layout);
    gridProps->addPropertyCmd<Vector2>(project, sceneId, result.grid, ComponentType::GridComponent, "cellSize", Vector2((float)cellWidth, (float)cellHeight));
    if (!add(gridProps, "set the Grid")) return false;

    const AssetRef rulesRef = project->makeAssetRef(request.tileRules, AssetPathBase::Assets);
    const int ruleLayers = (int)data->layers.size();

    // the Values layer: above the Rule layers, so it is the layers list's first row
    auto* valuesCmd = new CreateEntityCmd(project, sceneId, "Values", EntityCreationType::TILEMAP_LAYER, result.grid, false);
    if (!add(valuesCmd, "create the Values layer")) return false;
    result.values = valuesCmd->getEntity();
    auto* valuesProps = new MultiPropertyCmd();
    valuesProps->addPropertyCmd<AssetRef>(project, sceneId, result.values, ComponentType::TilemapLayerComponent, "tileRules", rulesRef);
    if (ruleLayers > 0) valuesProps->addPropertyCmd<int>(project, sceneId, result.values, ComponentType::MeshComponent, "sortingOrder", ruleLayers);
    if (!add(valuesProps, "set the Values layer")) return false;

    // one Rule layer per rule layer, the first on top
    for (int i = 0; i < ruleLayers; i++) {
        const TileRuleLayer& layer = data->layers[(size_t)i];
        auto* layerCmd = new CreateEntityCmd(project, sceneId, layer.name, EntityCreationType::TILEMAP_LAYER, result.grid, false);
        if (!add(layerCmd, "create a Rule layer")) return false;
        const Entity entity = layerCmd->getEntity();
        result.ruleLayers.push_back(entity);
        auto* props = new MultiPropertyCmd();
        if (!layer.tileset.path.empty()) {
            props->addPropertyCmd<AssetRef>(project, sceneId, entity, ComponentType::TilemapLayerComponent, "tileset", layer.tileset);
        } else {
            result.warnings.push_back("tileset_missing: the rule layer \"" + layer.name + "\" has no tileset, so its Rule layer draws nothing until one is set");
        }
        props->addPropertyCmd<AssetRef>(project, sceneId, entity, ComponentType::TilemapLayerComponent, "tileRules", rulesRef);
        props->addPropertyCmd<std::string>(project, sceneId, entity, ComponentType::TilemapLayerComponent, "ruleLayer", layer.name);
        props->addPropertyCmd<Entity>(project, sceneId, entity, ComponentType::TilemapLayerComponent, "valueSource", result.values);
        const int order = ruleLayers - 1 - i;
        if (order != 0) props->addPropertyCmd<int>(project, sceneId, entity, ComponentType::MeshComponent, "sortingOrder", order);
        if (!add(props, "set a Rule layer")) return false;
    }

    // the collider of the colliding values (R6)
    const auto collides = [](const TileValueDef& value) { return value.collision != TileValueCollision::None; };
    const auto firstColliding = std::find_if(data->values.begin(), data->values.end(), collides);
    if (firstColliding != data->values.end()) {
        if (!add(new AddComponentCmd(project, sceneId, result.values, ComponentType::Rigidbody2DComponent), "add the Rigidbody 2D")) return false;
        if (!add(new AddComponentCmd(project, sceneId, result.values, ComponentType::TilemapCollider2DComponent), "add the Tilemap Collider 2D")) return false;
        if (!add(new PropertyCmd<TileColliderSource>(project, sceneId, result.values, ComponentType::TilemapCollider2DComponent, "source", TileColliderSource::Values),
                 "set the collider's source")) {
            return false;
        }
        result.collider = true;
        result.firstValue = firstColliding->value;
    } else if (!data->values.empty()) {
        result.firstValue = data->values.front().value;
    }
    return true;
}

}  // namespace jasperengine::editor::tilemap
