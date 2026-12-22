// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

#include "tilemap/ValueOverlay.h"

#include "Engine.h"
#include "Project.h"
#include "component/TilemapLayerComponent.h"
#include "level/LevelQueries.h"
#include "math/Matrix4.h"
#include "render/SceneRender.h"
#include "scenetool/SceneTool.h"
#include "sceneview/SceneViewVisibility.h"
#include "subsystem/TilemapSystem.h"
#include "subsystem/TilemapValues.h"
#include "tilemap/TilemapSceneTools.h"
#include "util/UIProbe.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

using namespace jasperengine;
using namespace jasperengine::editor;

namespace jasperengine::editor::valueoverlay {

    // the most cells one view draws over: a far zoom shows the values around the view's centre
    constexpr int64_t kOverlayCells = 20000;

    ImU32 overlayColor(const TileValueTableRef& table, int value, int alpha) {
        int r = 255, g = 255, b = 255;
        if (const TileValueDef* def = table.find(value); def && def->color.size() == 7) std::sscanf(def->color.c_str(), "#%02x%02x%02x", &r, &g, &b);
        return IM_COL32(r, g, b, alpha);
    }

    Vector3 overlayWorld(const Matrix4& model, const TileGridSpec& spec, TilePoint point) {
        float local[3] = {0.0f, 0.0f, 0.0f};
        tilegrid::planeToLocal(spec, point, local);
        return model * Vector3(local[0], local[1], local[2]);
    }

    bool overlayRayToPlane(const Ray& ray, const Matrix4& inverse, const TileGridSpec& spec, TilePoint& out) {
        const Vector3 origin = inverse * ray.getOrigin();
        const Vector3 direction = inverse * (ray.getOrigin() + ray.getDirection()) - origin;
        const bool xz = spec.plane == TileGridPlane::XZ;
        const float planeValue = xz ? origin.y : origin.z;
        const float delta = xz ? direction.y : direction.z;
        if (std::fabs(delta) < 1e-9f) return false;
        const float t = -planeValue / delta;
        if (t < 0.0f) return false;
        const float local[3] = {origin.x + direction.x * t, origin.y + direction.y * t, origin.z + direction.z * t};
        out = tilegrid::localToPlane(spec, local);
        return true;
    }

    // one layer's cells in view; returns how many were filled
    size_t drawLayerValues(uint32_t sceneId, SceneRender& render, ImDrawList& list, Scene* scene, Entity entity, const TilemapLayerComponent& layer,
                           const TileGridSpec& spec) {
        const TileCells& cells = layer.cells.read();
        if (!levels::hasTransform(scene, entity) || !cells.hasTerrain()) return 0;
        const CellRect used = cells.usedRectWithTerrain();
        if (used.isEmpty()) return 0;
        // the cells the view shows: the plane under the canvas corners
        const Matrix4 model = levels::worldMatrixOf(scene, entity);
        const Matrix4 inverse = model.inverse();
        const float width = (float)(render.getViewWidth() > 0 ? render.getViewWidth() : Engine::getCanvasWidth());
        const float height = (float)(render.getViewHeight() > 0 ? render.getViewHeight() : Engine::getCanvasHeight());
        const float xs[4] = {0.0f, width, width, 0.0f};
        const float ys[4] = {0.0f, 0.0f, height, height};
        CellRect view;
        bool any = false;
        for (int i = 0; i < 4; i++) {
            TilePoint point;
            if (!overlayRayToPlane(render.screenToRay(xs[i], ys[i]), inverse, spec, point)) continue;
            view.merge(tilegrid::localToCell(spec, point));
            any = true;
        }
        CellRect rect = used;
        if (any) {
            // one ring more: staggered and isometric neighbours of a corner cell
            rect.minX = (int32_t)std::max<int64_t>(rect.minX, (int64_t)view.minX - 1);
            rect.minY = (int32_t)std::max<int64_t>(rect.minY, (int64_t)view.minY - 1);
            rect.maxX = (int32_t)std::min<int64_t>(rect.maxX, (int64_t)view.maxX + 1);
            rect.maxY = (int32_t)std::min<int64_t>(rect.maxY, (int64_t)view.maxY + 1);
            if (rect.minX > rect.maxX || rect.minY > rect.maxY) return 0;
        }
        if (rect.area() > kOverlayCells) {
            const CellCoord centre{(int32_t)(((int64_t)rect.minX + rect.maxX) / 2), (int32_t)(((int64_t)rect.minY + rect.maxY) / 2)};
            const int32_t half = (int32_t)(std::sqrt((double)kOverlayCells) / 2.0);
            rect = CellRect::of(CellCoord{centre.x - half, centre.y - half}, CellCoord{centre.x + half, centre.y + half});
        }
        const TileValueTableRef table = tilemapvalues::tableOf(layer);
        const TileLayerBounds bounds = tilemapvalues::layerBounds(scene, entity);
        size_t drawn = 0;
        cells.forEachCell(rect, [&](CellCoord cell, uint32_t, uint8_t value) {
            if (value == 0) return;
            const TileCellPolygon polygon = tilegrid::cellPolygon(spec, cell);
            ImVec2 points[6];
            for (int i = 0; i < polygon.count; i++) {
                if (!SceneTools::worldToScreen(sceneId, render, overlayWorld(model, spec, polygon.points[i]), points[i])) return;
            }
            // R4: a value outside its Level is stored but read by nothing
            const bool outside = bounds.bounded && !bounds.cells.contains(cell);
            list.AddConvexPolyFilled(points, polygon.count, overlayColor(table, value, outside ? 40 : 110));
            drawn++;
        });
        return drawn;
    }

}

namespace jasperengine::editor::tilemap {

void drawValueOverlay(Project* project, SceneProject& sceneProject, const ImVec2& canvasMin, const ImVec2& engineScale) {
    Scene* scene = sceneProject.scene;
    if (!project || !scene || !sceneProject.sceneRender || sceneProject.playState != ScenePlayState::STOPPED) return;
    auto layers = scene->getComponentArray<TilemapLayerComponent>();
    if (layers->size() == 0) return;
    const bool all = sceneProject.displaySettings.showValues;
    const TilemapTools& tools = TilemapTools::get();
    // the active Values layer while a tile tool is up on this scene
    const Entity active = tools.isToolActive() && tools.activeScene() == sceneProject.id ? tools.activeLayer() : NULL_ENTITY;
    if (!all && active == NULL_ENTITY) return;
    std::shared_ptr<TilemapSystem> system = scene->findSystem<TilemapSystem>();
    if (!system) return;
    SceneTools::setCanvas(sceneProject.id, canvasMin, engineScale);
    ImDrawList* list = ImGui::GetWindowDrawList();
    size_t drawn = 0;
    for (size_t i = 0; i < layers->size(); i++) {
        const Entity entity = layers->getEntity(i);
        const TilemapLayerComponent& layer = layers->getComponentFromIndex(i);
        if (!tilemapvalues::isValuesLayer(layer) || (!all && entity != active) || sceneview::isHidden(sceneProject, entity)) continue;
        drawn += valueoverlay::drawLayerValues(sceneProject.id, *sceneProject.sceneRender, *list, scene, entity, layer, system->layerSpec(entity, layer));
    }
    if (UIProbe::enabled()) {
        // the UI tests read how many value cells the overlay filled in the last frame
        const ImVec2 corner = list->GetClipRectMin();
        UIProbe::rect("tilemap.values.overlay." + std::to_string(drawn), corner.x + 1.0f, corner.y + 1.0f, corner.x + 2.0f, corner.y + 2.0f);
    }
}

}  // namespace jasperengine::editor::tilemap
