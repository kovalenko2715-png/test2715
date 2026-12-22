// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

#include "tilemap/TileRulesSceneLink.h"

#include "App.h"
#include "Backend.h"
#include "Project.h"
#include "Scene.h"
#include "Theme.h"
#include "component/TilemapLayerComponent.h"
#include "level/LevelQueries.h"
#include "object/Camera.h"
#include "render/SceneRender.h"
#include "render/SceneRender2D.h"
#include "scenetool/SceneTool.h"
#include "subsystem/TilemapSystem.h"
#include "subsystem/TilemapValues.h"
#include "tilemap/TileGridLayout.h"
#include "tilemap/TileRuleSolver.h"
#include "tilemap/TileRulesPool.h"
#include "tilemap/TileRulesWindow.h"
#include "tilemap/TilemapSceneTools.h"
#include "util/UIProbe.h"
#include "window/SceneWindow.h"

#include <algorithm>

using namespace jasperengine;
using namespace jasperengine::editor;

// file-local helpers in a namespace of their own: unity builds merge the editor's sources
namespace jasperengine::editor::tilerulesscenelink {

using namespace jasperengine::editor::tilemap;

    // a plane point of the layer in world space
    Vector3 planeToWorld(const TileLayerContext& context, TilePoint point) {
        float local[3] = {0.0f, 0.0f, 0.0f};
        tilegrid::planeToLocal(context.spec, point, local);
        // the layer's world matrix without its Transform's header (tools/check_fanout.py)
        return levels::worldMatrixOf(context.scene, context.entity) * Vector3(local[0], local[1], local[2]);
    }

    // the rule data a Rule layer solves with and its rule layer's index; false when it has none
    bool layerRules(const TilemapLayerComponent& layer, std::shared_ptr<const TileRulesRuntime>& rules, int& ruleLayer) {
        if (!tilemapvalues::isRuleLayer(layer)) return false;
        rules = TileRulesPool::get(layer.tileRules);
        if (!rules || !rules->data) return false;
        ruleLayer = rules->data->findLayer(layer.ruleLayer);
        return ruleLayer >= 0;
    }

}


namespace jasperengine::editor::tilemap {

namespace trsl = jasperengine::editor::tilerulesscenelink;

bool editRulesOfLayer(Project* project, uint32_t sceneId, Entity entity) {
    tilemap::TileRulesWindow* window = Backend::getApp().getTileRulesWindow();
    SceneProject* sceneProject = project ? project->getScene(sceneId) : nullptr;
    if (!window || !sceneProject || !sceneProject->scene || !sceneProject->scene->isEntityCreated(entity)) return false;
    const TilemapLayerComponent* layer = sceneProject->scene->findComponent<TilemapLayerComponent>(entity);
    if (!layer || layer->tileRules.empty()) return false;
    window->editRules(project->getAssetsPath() / TileRulesPool::pathOf(layer->tileRules), layer->ruleLayer);
    return true;
}

void drawSelectedRuleCells(Project* project, SceneProject& sceneProject, const ImVec2& canvasMin, const ImVec2& engineScale) {
    tilemap::TileRulesWindow* window = Backend::getApp().getTileRulesWindow();
    Scene* scene = sceneProject.scene;
    if (!project || !window || !window->isOpen() || !scene || !sceneProject.sceneRender) return;
    const TileRulesSelection selected = window->selectedRule();
    if (!selected.hasRule()) return;
    auto layers = scene->getComponentArray<TilemapLayerComponent>();
    // R91: a scene without Rule layers pays for this one look
    if (layers->size() == 0) return;
    ImDrawList* list = ImGui::GetWindowDrawList();
    size_t outlined = 0;
    bool canvasSet = false;
    for (size_t i = 0; i < layers->size(); i++) {
        const Entity entity = layers->getEntity(i);
        const TilemapLayerComponent& layer = layers->getComponentFromIndex(i);
        if (layer.ruleLayer != selected.ruleLayer || layer.tileRules.empty() || TileRulesPool::pathOf(layer.tileRules) != selected.assetPath) continue;
        std::shared_ptr<const TileRulesRuntime> rules;
        int ruleLayer = -1;
        if (!trsl::layerRules(layer, rules, ruleLayer)) continue;
        const std::vector<int> ids = ruleswindow::ruleIdsByOrder(*rules->data, ruleLayer, layer.enabledGroups);
        const auto found = std::find(ids.begin(), ids.end(), selected.ruleId);
        const TileEntries* entries = TilemapSystem::drawnEntries(layer);
        if (found == ids.end() || !entries) continue;
        const uint16_t order = (uint16_t)(found - ids.begin());
        const TileLayerContext context = TilemapTools::get().resolveLayer(sceneProject.id, entity);
        if (!context.layer || !context.transform) continue;
        if (!canvasSet) {
            SceneTools::setCanvas(sceneProject.id, canvasMin, engineScale);
            canvasSet = true;
        }
        for (const auto& [coord, chunk] : entries->chunks()) {
            int lastCell = -1;
            for (const TileEntry& entry : chunk.entries) {
                if (entry.order != order || (int)entry.cellIndex == lastCell) continue;
                lastCell = (int)entry.cellIndex;
                const TileCellPolygon polygon = tilegrid::cellPolygon(context.spec, entries->cellOf(coord, entry.cellIndex));
                ImVec2 points[6];
                bool visible = true;
                for (int p = 0; p < polygon.count && visible; p++) {
                    visible = SceneTools::worldToScreen(sceneProject.id, *sceneProject.sceneRender, trsl::planeToWorld(context, polygon.points[p]), points[p]);
                }
                if (!visible) continue;
                list->AddPolyline(points, polygon.count, IM_COL32(60, 230, 255, 230), ImDrawFlags_Closed, Theme::dpi(2.0f));
                outlined++;
            }
        }
    }
    if (UIProbe::enabled() && outlined > 0) {
        // the UI tests read how many cells the outline drew (a name, as the probe holds rects)
        const ImVec2 corner = list->GetClipRectMin();
        UIProbe::rect("tileRules.outline.cells." + std::to_string(outlined), corner.x + 1.0f, corner.y + 1.0f, corner.x + 2.0f, corner.y + 2.0f);
    }
}

bool selectGeneratedRule(Project* project, uint32_t sceneId, Entity entity, CellCoord cell) {
    tilemap::TileRulesWindow* window = Backend::getApp().getTileRulesWindow();
    SceneProject* sceneProject = project ? project->getScene(sceneId) : nullptr;
    if (!window || !window->isOpen() || !sceneProject || !sceneProject->scene) return false;
    const TilemapLayerComponent* layer = sceneProject->scene->findComponent<TilemapLayerComponent>(entity);
    std::shared_ptr<const TileRulesRuntime> rules;
    int ruleLayer = -1;
    if (!layer || !trsl::layerRules(*layer, rules, ruleLayer)) return false;
    const TileEntries* entries = TilemapSystem::drawnEntries(*layer);
    const std::span<const TileEntry> here = entries ? entries->at(cell) : std::span<const TileEntry>();
    if (here.empty()) return false;
    // the tile on top: the lowest order (the first rule draws on top, R16)
    uint16_t top = here.front().order;
    for (const TileEntry& entry : here) top = std::min(top, entry.order);
    const std::vector<int> ids = ruleswindow::ruleIdsByOrder(*rules->data, ruleLayer, layer->enabledGroups);
    if (top >= ids.size()) return false;
    window->editRules(project->getAssetsPath() / TileRulesPool::pathOf(layer->tileRules), layer->ruleLayer);
    window->selectRule(ids[top]);
    TilemapTools::get().notify("Rule " + std::to_string(ids[top]) + " made this tile");
    return true;
}

bool activeRuleLayer(Project* project, const std::string& assetPath, uint32_t& sceneId, Entity& entity) {
    if (!project) return false;
    const auto matches = [&](uint32_t id, Entity candidate) {
        SceneProject* sceneProject = project->getScene(id);
        if (!sceneProject || !sceneProject->scene || candidate == NULL_ENTITY || !sceneProject->scene->isEntityCreated(candidate)) return false;
        const TilemapLayerComponent* layer = sceneProject->scene->findComponent<TilemapLayerComponent>(candidate);
        return layer && tilemapvalues::isRuleLayer(*layer) && TileRulesPool::pathOf(layer->tileRules) == assetPath;
    };
    TilemapTools& tools = TilemapTools::get();
    if (matches(tools.activeScene(), tools.activeLayer())) {
        sceneId = tools.activeScene();
        entity = tools.activeLayer();
        return true;
    }
    const uint32_t selectedScene = project->getSelectedSceneId();
    for (Entity candidate : project->getSelectedEntities(selectedScene)) {
        if (matches(selectedScene, candidate)) {
            sceneId = selectedScene;
            entity = candidate;
            return true;
        }
    }
    return false;
}

bool ruleLayerCoverage(Project* project, uint32_t sceneId, Entity entity, TileRulesCoverageView& out, std::string& error) {
    const TileLayerContext context = TilemapTools::get().resolveLayer(sceneId, entity);
    std::shared_ptr<const TileRulesRuntime> rules;
    int ruleLayer = -1;
    if (!project || !context.layer || !trsl::layerRules(*context.layer, rules, ruleLayer)) {
        error = "Select a Rule layer of this asset (its Tile Rules and Rule Layer set)";
        return false;
    }
    const TilemapLayerComponent* values = context.layer->valueSource != NULL_ENTITY && context.scene->isEntityCreated(context.layer->valueSource)
                                              ? context.scene->findComponent<TilemapLayerComponent>(context.layer->valueSource)
                                              : nullptr;
    if (!values) {
        error = "The Rule layer has no Value Source";
        return false;
    }
    if (!context.tileset || !context.tileset->data) {
        error = "The Rule layer has no tileset";
        return false;
    }
    tilerules::SolveContext solve{*rules->data, ruleLayer, *context.tileset->data};
    solve.seed = context.layer->seed;
    solve.enabledGroups = context.layer->enabledGroups;
    solve.opaque = context.tileset->opaque;
    const TileLayerBounds bounds = tilemapvalues::layerBounds(context.scene, context.layer->valueSource);
    solve.bounded = bounds.bounded;
    solve.bounds = bounds.cells;
    solve.layout = context.spec.layout;
    const TileCells& cells = values->cells.read();
    out.title = context.layer->ruleLayer + " (" + context.scene->getEntityName(entity) + ")";
    out.coverage = tilerules::coverage(cells, solve, tilerules::solveRegion(cells, solve));
    out.frameCell = [project, sceneId, entity](const CellCoord& cell) {
        // the Scene view centred on the cell (2D; a 3D view keeps its camera)
        const TileLayerContext target = TilemapTools::get().resolveLayer(sceneId, entity);
        SceneProject* sceneProject = project->getScene(sceneId);
        SceneWindow* sceneWindow = Backend::getApp().getSceneWindow();
        if (!target.layer || !sceneProject || !sceneProject->sceneRender || !sceneWindow || sceneProject->sceneType == SceneType::SCENE_3D) return;
        const Vector3 world = trsl::planeToWorld(target, tilegrid::cellCenter(target.spec, cell));
        auto* render2D = static_cast<SceneRender2D*>(sceneProject->sceneRender);
        Camera* camera = sceneProject->sceneRender->getCamera();
        const float zoom = render2D->getZoom();
        const float x = world.x - (float)sceneWindow->getWidth(sceneId) * zoom * 0.5f;
        const float y = world.y - (float)sceneWindow->getHeight(sceneId) * zoom * 0.5f;
        const Vector3 position = camera->getPosition();
        const Vector3 aim = camera->getTarget();
        camera->setPosition(x, y, position.z);
        camera->setTarget(x, y, aim.z);
        sceneProject->needUpdateRender = true;
        project->setSelectedSceneId(sceneId);
    };
    return true;
}

}  // namespace jasperengine::editor::tilemap
