// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

// The Tilemap Layer Inspector's Tile Rules rows (docs/specs/S106-level-design.md R111, R134): Tile
// Rules (refused on a layer whose plane holds terrains, with the fix), Rule Layer (the asset's rule
// layers), and the rows of the layer's kind: a Rule layer's Value Source (the Values layers under its
// Grid), Enabled Groups (the rule layer's optional groups) and its read-only Generated Tiles; a Values
// layer's Runtime Rules. Then Edit Rules and Refresh. Every edit is one scene undo step.

#include "InspectorWindow.h"

#include "App.h"
#include "Backend.h"
#include "Out.h"
#include "component/TilemapLayerComponent.h"
#include "subsystem/TilemapSystem.h"
#include "subsystem/TilemapValues.h"
#include "tilemap/TileRulesPool.h"
#include "tilemap/TileRulesRefresh.h"
#include "tilemap/TileRulesWindow.h"

#include "imgui.h"

#include <string>
#include <utility>
#include <vector>

using namespace jasperengine;

namespace jasperengine::editor::inspectortilemaprules {

    // "Edit Rules" (R105): the Tile Rules window on the asset, its rule layer selected
    void editRules(Project* project, const AssetRef& rules, const std::string& ruleLayer) {
        const std::string path = TileRulesPool::pathOf(rules);
        if (path.empty()) return;
        if (tilemap::TileRulesWindow* window = Backend::getApp().getTileRulesWindow()) window->editRules(project->resolveAssetPath(path), ruleLayer);
    }

}

void editor::InspectorWindow::drawTilemapLayerRulesRows(ComponentType cpType, SceneProject* sceneProject, const std::vector<Entity>& entities,
                                                       const RowSettings& base) {
    Scene* scene = sceneProject->scene;
    RowSettings rules = base;
    rules.help = "A Tile Rules asset: without a Rule Layer this layer holds values; with one it draws that rule layer's tiles";
    // R134: a layer whose terrain plane holds terrains does not become a Values layer
    rules.assetRefusal = [scene](Entity entity, const AssetRef& asset) {
        const TilemapLayerComponent* layer = scene->findComponent<TilemapLayerComponent>(entity);
        if (!layer || asset.path.empty()) return std::string();
        const std::string refusal = tilemapvalues::tileRulesRefusal(*layer);
        return refusal.empty() ? std::string() : "Tile Rules refused on \"" + scene->getEntityName(entity) + "\": " + refusal;
    };
    propertyRow(RowPropertyType::Asset, cpType, "tileRules", "Tile Rules", sceneProject, entities, rules);

    // the rows below apply to layers with Tile Rules, by kind; mixed selections show the common ones
    bool allRules = true, anyRuleLayer = false, allValues = true;
    for (Entity entity : entities) {
        const TilemapLayerComponent& layer = scene->getComponent<TilemapLayerComponent>(entity);
        allRules = allRules && !layer.tileRules.empty();
        anyRuleLayer = anyRuleLayer || tilemapvalues::isRuleLayer(layer);
        allValues = allValues && tilemapvalues::isValuesLayer(layer);
    }
    if (!allRules) return;
    const TilemapLayerComponent& first = scene->getComponent<TilemapLayerComponent>(entities.front());
    const std::shared_ptr<const TileRulesRuntime> asset = TileRulesPool::get(first.tileRules);
    const TileRulesData* data = asset && asset->data ? asset->data.get() : nullptr;

    // Rule Layer: the asset's rule layers, or none (a Values layer)
    static std::vector<std::pair<std::string, std::string>> ruleLayerChoices;
    ruleLayerChoices.clear();
    ruleLayerChoices.emplace_back("", "None (Values layer)");
    if (data) {
        for (const TileRuleLayer& layer : data->layers) ruleLayerChoices.emplace_back(layer.name, layer.name);
    }
    RowSettings ruleLayer = base;
    ruleLayer.help = "The rule layer of the Tile Rules this layer draws. None: a Values layer";
    if (data) ruleLayer.stringChoices = &ruleLayerChoices;
    propertyRow(RowPropertyType::String, cpType, "ruleLayer", "Rule Layer", sceneProject, entities, ruleLayer);

    if (allValues) {
        RowSettings runtime = base;
        runtime.help = "Value changes in Play re-tile the Rule layers reading this layer, and its Tile Rules ship with the game";
        propertyRow(RowPropertyType::Bool, cpType, "runtimeRules", "Runtime Rules", sceneProject, entities, runtime);
        return;
    }
    if (!anyRuleLayer) return;

    // Value Source: the Values layers under the same Grid (R3)
    std::shared_ptr<TilemapSystem> system = scene->findSystem<TilemapSystem>();
    const Entity grid = system ? system->findGrid(entities.front()) : NULL_ENTITY;
    RowSettings source = base;
    source.help = "The Values layer whose values the rules read, under the same Grid";
    source.entityFilter.set(scene->getComponentId<TilemapLayerComponent>());
    auto layers = scene->getComponentArray<TilemapLayerComponent>();
    for (size_t i = 0; i < layers->size(); i++) {
        const Entity candidate = layers->getEntity(i);
        const bool fits = tilemapvalues::isValuesLayer(layers->getComponentFromIndex(i)) && (!system || system->findGrid(candidate) == grid);
        if (!fits) source.excludeEntities.push_back(candidate);
    }
    propertyRow(RowPropertyType::LocalEntity, cpType, "valueSource", "Value Source", sceneProject, entities, source);

    // Enabled Groups: the rule layer's optional groups (R24), only when it has some
    static std::vector<std::pair<std::string, std::string>> groupChoices;
    groupChoices.clear();
    const int layerIndex = data ? data->findLayer(first.ruleLayer) : -1;
    if (layerIndex >= 0) {
        for (const TileRuleGroup& group : data->layers[(size_t)layerIndex].groups) {
            if (group.optional) groupChoices.emplace_back(group.name, group.name);
        }
    }
    if (!groupChoices.empty()) {
        RowSettings groups = base;
        groups.help = "The optional rule groups this layer applies";
        groups.stringChoices = &groupChoices;
        propertyRow(RowPropertyType::StringSet, cpType, "enabledGroups", "Enabled Groups", sceneProject, entities, groups);
    }

    // the entries drawn, read-only
    ImGui::BeginDisabled();
    propertyRow(RowPropertyType::UInt, cpType, "generatedTiles", "Generated Tiles", sceneProject, entities);
    ImGui::EndDisabled();
}

void editor::InspectorWindow::drawTilemapLayerRulesButtons(SceneProject* sceneProject, Entity layerEntity) {
    Scene* scene = sceneProject->scene;
    const TilemapLayerComponent& layer = scene->getComponent<TilemapLayerComponent>(layerEntity);
    if (layer.tileRules.empty()) return;
    const bool ruleLayer = tilemapvalues::isRuleLayer(layer);
    if (ImGui::Button("Edit Rules")) inspectortilemaprules::editRules(project, layer.tileRules, layer.ruleLayer);
    ImGui::SetItemTooltip("Open the Tile Rules%s", ruleLayer ? " at this layer's rule layer" : "");
    ImGui::SameLine();
    if (ImGui::Button("Refresh##tileRulesRefresh")) {
        // the asset read again from its file, then every Rule layer reading it solves again
        const std::string path = TileRulesPool::pathOf(layer.tileRules);
        TileRulesPool::invalidate(path);
        tilemap::refreshTileRules(*project, path);
    }
    ImGui::SetItemTooltip("Read the Tile Rules again and re-solve the Rule layers that use them");
}
