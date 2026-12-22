// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

#include "tilemap/ValueBrush.h"

#include "tilemap/TileRules.h"

#include <string>
#include <unordered_set>

namespace jasperengine::editor::tilemap {

    namespace {

        PixelProblem valueBrushProblem(const char* kind, std::string message, std::string fix, std::string field = {}) {
            PixelProblem p;
            p.kind = kind;
            p.field = std::move(field);
            p.message = std::move(message);
            p.fix = std::move(fix);
            return p;
        }

        PixelProblem valueRegionTooLarge(int64_t cells) {
            return valueBrushProblem("region_too_large",
                                     "the operation covers " + std::to_string(cells) + " cells, more than the limit of " + std::to_string(MAX_TILE_REGION_CELLS),
                                     "work on a smaller region, or fill inside a closed area");
        }

        bool valueInRange(int value, BrushEdit& edit) {
            if (value >= TILE_VALUE_EMPTY && value <= MAX_TILE_VALUE) return true;
            edit.error = valueBrushProblem("unknown_value", std::to_string(value) + " is outside 0 (erase) to 254", "use a value of the layer's Tile Rules", "value");
            return false;
        }

        bool valueInside(const ValueTarget& target, CellCoord cell) {
            return !target.bounds.bounded || target.bounds.cells.contains(cell);
        }

    }

    bool writeValueCells(const ValueTarget& target, std::span<const CellCoord> cells, int value, BrushEdit& edit, ValueWriteCount* count) {
        edit.error = PixelProblem();
        if (!valueInRange(value, edit)) return false;
        for (const CellCoord& cell : cells) {
            if (!valueInside(target, cell)) {
                if (count) count->clipped++;
                continue;
            }
            edit.patch.setTerrainValue(target.cells, cell, (uint8_t)value);
            if (count) count->written++;
        }
        return true;
    }

    bool boxValues(const ValueTarget& target, const CellRect& rect, int value, BrushEdit& edit, ValueWriteCount* count) {
        edit.error = PixelProblem();
        std::vector<CellCoord> cells;
        if (!boxCells(rect, cells, edit.error)) return false;
        return writeValueCells(target, cells, value, edit, count);
    }

    bool lineValues(const ValueTarget& target, CellCoord from, CellCoord to, int value, BrushEdit& edit, ValueWriteCount* count) {
        edit.error = PixelProblem();
        if (tilegrid::distance(target.grid, from, to) >= MAX_TILE_REGION_CELLS) {
            edit.error = valueRegionTooLarge(tilegrid::distance(target.grid, from, to));
            return false;
        }
        const std::vector<CellCoord> cells = tilegrid::line(target.grid, from, to);
        return writeValueCells(target, cells, value, edit, count);
    }

    bool floodValueCells(const ValueTarget& target, CellCoord start, std::vector<CellCoord>& out, PixelProblem& error) {
        out.clear();
        if (!valueInside(target, start)) return true;
        const uint8_t wanted = target.cells.getTerrainValue(start);
        std::unordered_set<CellCoord, CellCoordHash> visited;
        visited.insert(start);
        out.push_back(start);
        std::vector<CellCoord> around;
        for (size_t head = 0; head < out.size(); head++) {
            around.clear();
            tilegrid::sideNeighbours(target.grid, out[head], around);
            for (const CellCoord& next : around) {
                if (visited.count(next) != 0 || !valueInside(target, next) || target.cells.getTerrainValue(next) != wanted) continue;
                if ((int64_t)out.size() >= MAX_TILE_REGION_CELLS) {
                    error = valueRegionTooLarge(MAX_TILE_REGION_CELLS + 1);
                    out.clear();
                    return false;
                }
                visited.insert(next);
                out.push_back(next);
            }
        }
        return true;
    }

    bool floodValues(const ValueTarget& target, CellCoord start, int value, BrushEdit& edit, ValueWriteCount* count) {
        edit.error = PixelProblem();
        if (!valueInRange(value, edit)) return false;
        if (!valueInside(target, start)) {
            if (count) count->clipped++;
            return true;
        }
        std::vector<CellCoord> cells;
        if (!floodValueCells(target, start, cells, edit.error)) return false;
        return writeValueCells(target, cells, value, edit, count);
    }

    int pickValue(const ValueTarget& target, CellCoord cell) {
        return valueInside(target, cell) ? (int)target.cells.getTerrainValue(cell) : TILE_VALUE_EMPTY;
    }

}
