// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

// A tilemap made from a Tile Rules asset (docs/specs/S106-level-design.md R94, R119, D2): a Grid, a
// Values layer reading the asset's value table, one Rule layer per rule layer of the asset (named
// after it, drawing with its tileset, its Value Source the Values layer) and, when a value collides,
// a Rigidbody2D and a Tilemap Collider 2D with source Values on the Values layer. The one creation
// the Create Tilemap dialog (a template chosen, or a dropped .tilerules) and edit_tilemap's `create`
// with a .tilerules `tileset` share.
//
// The commands go on the scene's history and are left ungrouped, so the caller groups them with its
// own (the dialog's tileset, edit_tilemap's values) into one undo step; on failure everything this
// added is undone. A new asset (`document`) is written in the same step, as the dialog writes a new
// tileset: a WriteFilesCmd on the scene's history, the TileRulesPool given the written document.
//
// Draw order: the asset's first rule layer on top (its Order in Layer the highest of the Rule layers),
// and the Values layer, which draws nothing, above them, so it is the layers list's first row.

#pragma once

#include "ecs/Entity.h"
#include "math/Vector3.h"
#include "tilemap/TileGridLayout.h"
#include "tilemap/TileRules.h"

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace jasperengine::editor {
    class Project;
}

namespace jasperengine::editor::tilemap {

    struct RuleTilemapRequest {
        std::string tileRules;                           // the .tilerules, assets-relative
        std::shared_ptr<const TileRulesData> document;   // set: written to tileRules in the step (a new asset)
        std::string name = "Grid";
        Entity parent = NULL_ENTITY;
        bool hasPosition = false;
        Vector3 position;
        TileGridLayout layout = TileGridLayout::Rectangle;
        // the Grid's Cell Size in world units; 0: the first rule layer's tileset's tile size over
        // the project's Pixels Per Unit (16 pixels when no rule layer has a tileset)
        double cellWidth = 0.0;
        double cellHeight = 0.0;
    };

    struct RuleTilemapResult {
        Entity grid = NULL_ENTITY;
        Entity values = NULL_ENTITY;
        std::vector<Entity> ruleLayers;                  // in the asset's rule layer order
        bool collider = false;                           // a Tilemap Collider 2D was added
        int firstValue = 0;                              // the value a brush starts with: the first colliding one, else the first
        std::vector<std::string> warnings;               // tileset_missing: a rule layer without a tileset
    };

    // the asset of `request` (its document, else the file through TileRulesPool); null with `error`
    std::shared_ptr<const TileRulesData> ruleTilemapAsset(const RuleTilemapRequest& request, std::string& error);

    // adds the creation's commands to the scene's history (see above); false with `kind`
    // (tile_rules_missing, unknown_rule_layer, layout_mismatch, invalid_value) and `error`, nothing left
    bool addRuleTilemap(Project* project, uint32_t sceneId, const RuleTilemapRequest& request, RuleTilemapResult& result, std::string& kind,
                        std::string& error);

}
