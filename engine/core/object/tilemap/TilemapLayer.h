// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

// A Tilemap Layer in Lua and C++ scripts (docs/specs/S50-grid-tilemap.md R29, R80, §6.4). Edits
// write the cells; the TilemapSystem redraws the touched chunks once per frame, whatever the
// number of edits, and a Tilemap Collider 2D rebuilds them before the next 2D query or physics
// step. Edits in Play are not saved. Main thread only (ECS).

#ifndef OBJECT_TILEMAP_LAYER_H
#define OBJECT_TILEMAP_LAYER_H

#include "object/Mesh.h"
#include "component/TilemapLayerComponent.h"
#include "math/Rect.h"
#include "subsystem/TilemapValues.h"
#include "tilemap/TileGridLayout.h"
#include "tilemap/TilesetPool.h"

#include <memory>
#include <string>
#include <vector>

namespace jasperengine{

    // Lua `Tileset`: the lookups of the layer's tileset
    class JASPERENGINE_API TilesetHandle{
    public:
        TilesetHandle() = default;
        explicit TilesetHandle(std::shared_ptr<const TilesetRuntime> runtime);

        bool isValid() const { return (bool)runtime; }
        int32_t findTile(const std::string& name) const;
        std::string getTileName(int32_t tile) const;
        int getTileCount() const;
        int getTerrainCount() const;
        int findTerrain(const std::string& name) const;
        std::string getTerrainName(int terrain) const;
        const TilePropertyValue* findProperty(int32_t tile, const std::string& name) const;
        int getNavArea(int32_t tile) const;
        const TilesetData* data() const { return runtime ? runtime->data.get() : nullptr; }

    private:
        std::shared_ptr<const TilesetRuntime> runtime;
    };

    class JASPERENGINE_API TilemapLayer: public Mesh{
    public:
        explicit TilemapLayer(Scene* scene);
        TilemapLayer(Scene* scene, Entity entity);
        virtual ~TilemapLayer();

        TilemapLayer(const TilemapLayer& rhs);
        TilemapLayer& operator=(const TilemapLayer& rhs);

        TileCells& editCells();
        const TileCells& readCells() const;
        TileGridSpec gridSpec() const;
        TilesetHandle getTileset() const;

        // false, writing nothing, on a Values layer (S106 R2: tilemapvalues::valuesLayerError)
        bool setCell(int x, int y, int tile, uint32_t flags = 0);
        bool eraseCell(int x, int y);
        int getTile(int x, int y, uint32_t* flags = nullptr) const;
        // false, writing nothing, past MAX_TILE_REGION_CELLS (R79 region_too_large) or on a Values layer
        bool fill(int x0, int y0, int x1, int y1, int tile, uint32_t flags = 0);
        void clear();

        CellRect getUsedRect() const;
        // the used rect as a Rect in cells (x, y of its bottom-left cell, width, height)
        Rect getUsedRectArea() const;
        int getCellCount() const;
        int getChunkCount() const;

        // the cell a world point falls in: logical on a dual-grid layer
        CellCoord worldToCell(const Vector3& world) const;
        // a cell's anchor in world space
        Vector3 cellToWorld(int x, int y) const;
        // the shown tile at a world point: false outside any tile. A cell without a painted tile
        // shows its top generated or baked tile, found by its anchor cell (S106 R42)
        bool getCellAt(const Vector3& world, int& tile, CellCoord& cell) const;

        // terrain (R23-R25): "" and false with `error` on a bad name or mode; the tile cells around
        // re-chosen by the solver
        bool paintTerrain(const CellRect& rect, int terrainIndex, std::string& error);
        int getTerrain(int x, int y) const;
        bool refreshAutotile(const CellRect& rect, std::string& error);

        // ---- Values layers and Rule layers (docs/specs/S106-level-design.md R2, R5, R9, R125, §6.4)
        bool isValuesLayer() const;
        bool isRuleLayer() const;
        // R134: sets tileRules (an empty ref clears it); false with `error` on a layer whose
        // plane holds terrains
        bool setTileRules(const AssetRef& tileRules, std::string& error);
        // a cell's value: 0 when empty or outside the layer's bounds (R4)
        int getValue(int x, int y) const;
        // a value (0 erases) to a cell or the inclusive rectangle; false with `error` (not a Values
        // layer, unknown_value, region_too_large). `result` counts the cells written and those
        // outside the bounds (clipped_cells, R4)
        bool setValue(int x, int y, int value, std::string& error, TileValueWrite* result = nullptr);
        bool fillValue(int x0, int y0, int x1, int y1, int value, std::string& error, TileValueWrite* result = nullptr);
        // the value table it reads (cooked, else its asset's; unknown when that did not load, R136)
        TileValueTableRef getValueTable() const;
        std::string getValueName(int value) const;
        // a value's number by name; 0 when the table lacks it
        int findValue(const std::string& name) const;
        // the cells of the rectangle holding `value` (R5), bottom row first; false past
        // MAX_TILE_REGION_CELLS
        bool findValueCells(const CellRect& rect, int value, std::vector<CellCoord>& out) const;
        // the rectangle of the cells holding a value (empty when none)
        CellRect getValueUsedRect() const;
        // R24: enables or disables an optional group of a Rule layer's rule layer
        bool setRuleGroupEnabled(const std::string& group, bool enabled, std::string& error);
        // R125: the Rule layer re-solves all its cells, or a rectangle's, at the next update
        bool refreshRules(std::string& error);
        bool refreshRules(const CellRect& rect, std::string& error);
        // the generated (a Rule layer) or baked tiles anchored at a cell, in rule order: the first
        // is drawn on top (R16, R36)
        std::vector<TileEntry> getGeneratedTiles(int x, int y) const;
    };

}

#endif //OBJECT_TILEMAP_LAYER_H
