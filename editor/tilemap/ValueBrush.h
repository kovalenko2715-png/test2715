// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

// The value brushes of a Values layer (docs/specs/S106-level-design.md R2, R4, R96, D1, D11): Paint,
// Box, Line, Flood, Eraser and Picker over the layer's values, which live in its terrain plane (D1).
// The one implementation the Scene-view tools and edit_tilemap's `values` op share. Pure over the
// cell store and the layer's bounds: no Project, no UI.
//
// A write goes through the edit's TileCellPatch (TilemapBrush.h's BrushEdit), so a stroke shows live,
// reverts on Esc and ends as one TilemapCellsCmd, exactly as a tile stroke does. Under a Level (R4)
// the cells outside the layer's bounds are not written: they are counted (`clipped_cells`) and left
// alone. Value 0 erases. Values are not checked against a table here: the caller resolves names and
// refuses a number its table lacks (tilemapvalues::valueByName).

#pragma once

#include "subsystem/TilemapValues.h"
#include "tilemap/TilemapBrush.h"

#include <cstdint>
#include <span>
#include <vector>

namespace jasperengine::editor::tilemap {

    // the Values layer a value brush edits
    struct ValueTarget {
        TileCells& cells;                // the layer's store: values in its terrain plane
        TileGridSpec grid;
        TileLayerBounds bounds;          // R4: under a Level, the cells it may hold
    };

    // what a value write did: cells written (changed or not) and cells left outside the bounds
    struct ValueWriteCount {
        uint64_t written = 0;
        uint64_t clipped = 0;
    };

    // `value` (0 erases, else 1 to 254) in each of `cells` inside the bounds; false (nothing
    // written) with unknown_value for a number outside 0 to 254
    bool writeValueCells(const ValueTarget& target, std::span<const CellCoord> cells, int value, BrushEdit& edit, ValueWriteCount* count = nullptr);
    // a box (region_too_large past MAX_TILE_REGION_CELLS)
    bool boxValues(const ValueTarget& target, const CellRect& rect, int value, BrushEdit& edit, ValueWriteCount* count = nullptr);
    // the cells of tilegrid::line from `from` to `to`
    bool lineValues(const ValueTarget& target, CellCoord from, CellCoord to, int value, BrushEdit& edit, ValueWriteCount* count = nullptr);
    // the cells connected to `start` through the layout's sides that hold its value, inside the
    // bounds (none when `start` is outside them); region_too_large past MAX_TILE_REGION_CELLS (an
    // empty cell of an unbounded layer reaches that far)
    bool floodValueCells(const ValueTarget& target, CellCoord start, std::vector<CellCoord>& out, PixelProblem& error);
    bool floodValues(const ValueTarget& target, CellCoord start, int value, BrushEdit& edit, ValueWriteCount* count = nullptr);
    // the value a cell holds as the layer's readers see it: 0 when empty or outside the bounds
    int pickValue(const ValueTarget& target, CellCoord cell);

}
