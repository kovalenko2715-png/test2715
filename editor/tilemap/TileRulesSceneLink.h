// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

// The Tile Rules window and the open scenes (docs/specs/S106-level-design.md R110): the Scene
// view's outline of the cells where the selected rule added tiles, the Alt+click that selects the
// rule which made a generated tile, and the coverage of a Rule layer (R27) for the window's panel,
// whose cells frame the Scene view on a click.

#pragma once

#include "ecs/Entity.h"
#include "tilemap/TileTypes.h"

#include "imgui.h"

#include <cstdint>
#include <string>

namespace jasperengine::editor {
    class Project;
    struct SceneProject;
}

namespace jasperengine::editor::tilemap {

    struct TileRulesCoverageView;

    // "Edit Rules" (R105, R111): opens the Tile Rules window on a Tilemap Layer's .tilerules with its
    // rule layer selected (a Values layer: the asset's first); false when the layer has no Tile Rules
    bool editRulesOfLayer(Project* project, uint32_t sceneId, Entity layer);

    // The Scene view, each frame: outlines the cells of the view's Rule layers where the rule the
    // Tile Rules window has selected added a tile (nothing when no rule is selected)
    void drawSelectedRuleCells(Project* project, SceneProject& sceneProject, const ImVec2& canvasMin, const ImVec2& engineScale);

    // Alt+click (the tile tools): with the Tile Rules window open, the top generated tile of a Rule
    // layer's cell selects the rule that made it in the window; false (nothing done) when the
    // window is closed or the cell has none
    bool selectGeneratedRule(Project* project, uint32_t sceneId, Entity layer, CellCoord cell);

    // The coverage panel's input for a Rule layer of the asset (R27): its cells holding a value no
    // rule drew, by value, and the tiles its tileset lacks; a click on a cell centres the Scene view
    // on it. False with `error` when the layer is not a Rule layer that can be solved.
    bool ruleLayerCoverage(Project* project, uint32_t sceneId, Entity layer, TileRulesCoverageView& out, std::string& error);
    // the Tile Palette's active layer, else the selected GameObject of the selected scene, when it is
    // a Rule layer of `assetPath`; false otherwise
    bool activeRuleLayer(Project* project, const std::string& assetPath, uint32_t& sceneId, Entity& layer);

}
