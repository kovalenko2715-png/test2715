// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

#ifndef TILEMAP_LAYER_COMPONENT_H
#define TILEMAP_LAYER_COMPONENT_H

#include "Export.h"
#include "asset/AssetRef.h"
#include "ecs/Entity.h"
#include "math/Vector2.h"
#include "math/Vector4.h"
#include "tilemap/TileCells.h"
#include "tilemap/TileEntries.h"
#include "tilemap/TileValueTable.h"

#include <memory>
#include <string>
#include <vector>

namespace jasperengine{

    struct TilemapLayerState;

    // Unity's Tilemap, Godot's TileMapLayer (docs/specs/S50-grid-tilemap.md R2-R6, R27, R31-R37):
    // the cells of one Tileset on the nearest Grid on its GameObject or above (without one, a
    // Rectangle grid of the tileset's tile size). Drawn in chunks through S52's instance batches as
    // the instances of its GameObject's MeshComponent, which holds its material and its Sorting
    // Layer and Order in Layer, as a Sprite's does. The cells are saved per chunk ("chunks").
    //
    // Tile Rules (docs/specs/S106-level-design.md R2, R11, §6.3): with tileRules set and ruleLayer
    // empty the layer is a Values layer (its terrain plane holds values of the asset's table, it
    // holds no tiles and draws nothing); with ruleLayer naming one of the asset's rule layers it is
    // a Rule layer, drawing that rule layer's output for the Values layer valueSource names.
    struct JASPERENGINE_API TilemapLayerComponent{
        bool enabled = true;
        // the cell encoding's version (R85): a later change bumps it with a migration
        int version = 1;
        AssetRef tileset;
        // ---- Tile Rules (S106): a .tilerules (AssetKind::TileRules)
        AssetRef tileRules;
        // a Rule layer's rule layer in tileRules; empty: a Values layer
        std::string ruleLayer;
        // a Rule layer's Values layer, under the same Grid (R3)
        Entity valueSource = NULL_ENTITY;
        // the optional groups a Rule layer enables (R24)
        std::vector<std::string> enabledGroups;
        // a Values layer: value writes in Play re-solve its Rule layers, and the .tilerules ships (R9, R138)
        bool runtimeRules = false;
        // the material colour (colour x opacity), linear
        Vector4 tint = Vector4(1.0f, 1.0f, 1.0f, 1.0f);
        TilemapRenderMode mode = TilemapRenderMode::Chunk;
        // 8, 16, 32 or 64 cells a side
        int chunkSize = 32;
        // moves every tile's anchor, in cells (0, 0: R8's anchor)
        Vector2 tileAnchor = Vector2(0.0f, 0.0f);
        float animationSpeed = 1.0f;
        // tiles drawn half a cell down-left, between four logical cells (R27)
        bool dualGrid = false;
        // the random and terrain choices' seed (R22)
        uint32_t seed = 0;
        TilemapGpuResidency gpuResidency = TilemapGpuResidency::Visible;
        // the cells (saved as "chunks", R86)
        TileCellsRef cells;
        // entries drawn over the cells (R35, R40, R135): an import's stacked, off-grid or
        // translucent tiles on a layer without tileRules; a Rule layer's solved output in a
        // cooked scene only (R138: the editor never saves a Rule layer's)
        TileEntriesRef bakedTiles;
        // cooked scenes only (R138): a Values layer's value table, so a player needs no .tilerules
        TileValueTable valueTable;

        // ---- runtime (not saved)
        std::shared_ptr<TilemapLayerState> state;
        // what the Inspector shows: non-empty cells and chunks
        uint32_t cellCount = 0;
        uint32_t chunkCount = 0;
        // R111: the entries drawn (a Rule layer's generated tiles, else the baked ones), and how
        // many solves of its Tile Rules ran (one per frame that re-solved anything: R88)
        uint32_t generatedTiles = 0;
        uint32_t ruleSolves = 0;
        // a field changed (the system re-reads the tileset and rebuilds every chunk)
        bool needUpdate = true;
        // the Scene view's Focus On (S50 R65): multiplies the tint's alpha while another layer has focus
        float focusDim = 1.0f;
    };

}

#endif //TILEMAP_LAYER_COMPONENT_H
