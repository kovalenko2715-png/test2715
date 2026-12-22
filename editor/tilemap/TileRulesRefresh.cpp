// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

#include "TileRulesRefresh.h"

#include "Project.h"
#include "Scene.h"
#include "subsystem/TilemapSystem.h"

using namespace jasperengine;
using namespace jasperengine::editor;

void tilemap::refreshTileRules(Project& project, const std::string& assetsPath) {
    for (SceneProject* sceneProject : project.getScenesAndPrefabStages()) {
        if (!sceneProject->scene) continue;
        if (std::shared_ptr<TilemapSystem> tilemaps = sceneProject->scene->findSystem<TilemapSystem>()) tilemaps->refreshRules(assetsPath);
        sceneProject->needUpdateRender = true;
    }
}
