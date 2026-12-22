// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

// The brush operations (docs/specs/S50-grid-tilemap.md R21, R22, R26-R28, AC6) against golden ASCII
// grids written by hand from the rules, on every layout; the top line is the highest row. One undo
// of TilemapCellsCmd restores the cells exactly (D10), and two runs give identical cells (R28).
// S106 AC9 (R26, R40, R42, D11): a tile painted on a Rule layer hides the cell's generated tiles and
// erasing shows them again; painting and erasing take a baked layer's entries of their cells; one
// undo of a stroke restores cells, values and entries exactly. The value brushes (R4, R96).

#include "tilemap/TilemapBrush.h"
#include "tilemap/TilemapCellsCmd.h"
#include "tilemap/ValueBrush.h"

#include "tilemap/TileRuleSolver.h"
#include "tilemap/TileRules.h"
#include "tilemap/TilemapChunkBuilder.h"

#include "Project.h"
#include "command/CommandHandle.h"
#include "component/TilemapLayerComponent.h"
#include "support/EditorTestSupport.h"
#include "support/TestTempDir.h"

#include "json.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <vector>

namespace TilemapBrushTest_cpp {

namespace fs = std::filesystem;
using namespace jasperengine;
using namespace jasperengine::editor;
using namespace jasperengine::editor::tilemap;

namespace {

    TileGridSpec layoutSpec(TileGridLayout layout) {
        TileGridSpec spec;
        spec.layout = layout;
        return spec;
    }

    const TileGridLayout kLayouts[] = {TileGridLayout::Rectangle, TileGridLayout::Isometric, TileGridLayout::IsometricStaggered, TileGridLayout::Hexagon};

    // tiles 0, 1 and 2, no pixels: the brush only needs their ids and probabilities
    TilesetData makeTileset() {
        TilesetData data;
        for (int i = 0; i < 3; i++) data.addTile(0, i, 0);
        return data;
    }

    // one row per line, the highest row first, '.' empty, the tile id's digit otherwise
    std::string tilemapBrushRender(const TileCells& cells, const CellRect& rect) {
        std::string out;
        for (int64_t y = rect.maxY; y >= rect.minY; y--) {
            if (y != rect.maxY) out += '\n';
            for (int64_t x = rect.minX; x <= rect.maxX; x++) {
                const uint32_t value = cells.get(CellCoord{(int32_t)x, (int32_t)y});
                out += cellValueEmpty(value) ? '.' : (char)('0' + cellValueTile(value));
            }
        }
        return out;
    }

    CellRect rectOf(int minX, int minY, int maxX, int maxY) {
        return CellRect::of(CellCoord{minX, minY}, CellCoord{maxX, maxY});
    }

    // a terrain set with one tile of the terrain and every peering "any": it fits every cell of
    // the terrain, so a test reads the terrain plane's effect without a template's tiles
    TilesetData makeTerrainTileset(TileShape shape, TerrainMode mode) {
        TilesetData data;
        data.shape = shape;
        TerrainSetDef set;
        set.name = "Ground";
        set.mode = mode;
        set.terrains.push_back(TerrainDef{"Grass", "#00ff00"});
        data.terrainSets.push_back(set);
        data.addTile(0, 0, 0);
        data.tiles[0].terrain.set = 0;
        data.tiles[0].terrain.center = mode == TerrainMode::DualGrid ? -1 : 0;
        return data;
    }

}

TEST(TilemapBrush, StampKeepsOffsetsFromTheAnchorOnEveryLayout) {
    for (TileGridLayout layout : kLayouts) {
        TileCells cells;
        const TilesetData tileset = makeTileset();
        BrushTarget target{cells, &tileset, layoutSpec(layout)};
        BrushEdit edit;
        BrushStamp stamp;
        stamp.cells = {{0, 0, 1, 0}, {1, 0, 2, 0}, {0, 1, 0, 0}};
        ASSERT_TRUE(paintStamp(target, stamp, CellCoord{1, 1}, PaintOptions{}, edit));
        EXPECT_EQ(tilemapBrushRender(cells, rectOf(0, 0, 3, 3)), "....\n.0..\n.12.\n....") << (int)layout;
        EXPECT_EQ(edit.patch.changes().size(), 3u);
    }
}

TEST(TilemapBrush, UnknownTileIsRefusedAndWritesNothing) {
    TileCells cells;
    const TilesetData tileset = makeTileset();
    BrushTarget target{cells, &tileset, layoutSpec(TileGridLayout::Rectangle)};
    BrushEdit edit;
    EXPECT_FALSE(paintStamp(target, BrushStamp::single(9), CellCoord{0, 0}, PaintOptions{}, edit));
    EXPECT_EQ(edit.error.kind, "unknown_tile");
    EXPECT_TRUE(cells.empty());
    EXPECT_FALSE(edit.error.fix.empty());
}

TEST(TilemapBrush, TransposeIsRefusedOnHexagonsOnly) {
    TileCells cells;
    const TilesetData tileset = makeTileset();
    const BrushStamp stamp = BrushStamp::single(0, TILE_TRANSPOSE);
    {
        BrushTarget target{cells, &tileset, layoutSpec(TileGridLayout::Hexagon)};
        BrushEdit edit;
        EXPECT_FALSE(paintStamp(target, stamp, CellCoord{0, 0}, PaintOptions{}, edit));
        EXPECT_EQ(edit.error.kind, "layout_mismatch");
    }
    for (TileGridLayout layout : {TileGridLayout::Rectangle, TileGridLayout::Isometric, TileGridLayout::IsometricStaggered}) {
        BrushTarget target{cells, &tileset, layoutSpec(layout)};
        BrushEdit edit;
        EXPECT_TRUE(paintStamp(target, stamp, CellCoord{0, 0}, PaintOptions{}, edit)) << (int)layout;
    }
    EXPECT_EQ(cells.get(CellCoord{0, 0}) & TILE_TRANSFORM_MASK, TILE_TRANSPOSE);
}

TEST(TilemapBrush, NoTilesetIsATypedError) {
    TileCells cells;
    BrushTarget target{cells, nullptr, layoutSpec(TileGridLayout::Rectangle)};
    BrushEdit edit;
    EXPECT_FALSE(paintStamp(target, BrushStamp::single(0), CellCoord{0, 0}, PaintOptions{}, edit));
    EXPECT_EQ(edit.error.kind, "tileset_missing");
}

TEST(TilemapBrush, BoxFillRepeatsTheStampFromTheBottomLeftCell) {
    for (TileGridLayout layout : kLayouts) {
        TileCells cells;
        const TilesetData tileset = makeTileset();
        BrushTarget target{cells, &tileset, layoutSpec(layout)};
        BrushEdit edit;
        BrushStamp stamp;
        stamp.cells = {{0, 0, 1, 0}, {1, 0, 2, 0}};
        ASSERT_TRUE(boxFill(target, stamp, rectOf(1, 1, 4, 2), PaintOptions{}, edit));
        EXPECT_EQ(tilemapBrushRender(cells, rectOf(0, 0, 5, 3)), "......\n.1212.\n.1212.\n......") << (int)layout;
    }
}

TEST(TilemapBrush, BoxOverTheRegionLimitIsTyped) {
    TileCells cells;
    const TilesetData tileset = makeTileset();
    BrushTarget target{cells, &tileset, layoutSpec(TileGridLayout::Rectangle)};
    BrushEdit edit;
    EXPECT_FALSE(boxFill(target, BrushStamp::single(0), rectOf(0, 0, 2000, 1000), PaintOptions{}, edit));
    EXPECT_EQ(edit.error.kind, "region_too_large");
    EXPECT_TRUE(cells.empty());
}

// a box over the whole int32 range has 2^64 cells: its count must not wrap past the limit
TEST(TilemapBrush, BoxesAtTheInt32ExtremesAreTyped) {
    TileCells cells;
    const TilesetData tileset = makeTileset();
    BrushTarget target{cells, &tileset, layoutSpec(TileGridLayout::Rectangle)};
    const CellRect all = rectOf(INT32_MIN, INT32_MIN, INT32_MAX, INT32_MAX);
    BrushEdit edit;
    EXPECT_FALSE(boxFill(target, BrushStamp::single(0), all, PaintOptions{}, edit));
    EXPECT_EQ(edit.error.kind, "region_too_large");
    BrushEdit erase;
    EXPECT_FALSE(eraseBox(target, all, erase));
    EXPECT_EQ(erase.error.kind, "region_too_large");
    BrushEdit row;
    EXPECT_FALSE(boxFill(target, BrushStamp::single(0), rectOf(INT32_MIN, 0, INT32_MAX, 0), PaintOptions{}, row));
    EXPECT_EQ(row.error.kind, "region_too_large");
    EXPECT_TRUE(cells.empty());
}

TEST(TilemapBrush, LineFollowsEachLayout) {
    struct Case {
        TileGridLayout layout;
        CellCoord to;
        CellRect region;
        const char* golden;
    };
    const Case cases[] = {
        // Bresenham: (0,0) (1,1) (2,1) (3,2) (4,2)
        {TileGridLayout::Rectangle, {4, 2}, rectOf(0, 0, 4, 2), "...11\n.11..\n1...."},
        {TileGridLayout::Isometric, {4, 2}, rectOf(0, 0, 4, 2), "...11\n.11..\n1...."},
        // three diamond steps east: (0,0) (0,1) (1,2) (1,3), the staggered rows' own shift
        {TileGridLayout::IsometricStaggered, {1, 3}, rectOf(0, 0, 1, 3), ".1\n.1\n1.\n1."},
        // a straight NE ray of hexes (no rounding): the same four cells
        {TileGridLayout::Hexagon, {1, 3}, rectOf(0, 0, 1, 3), ".1\n.1\n1.\n1."},
    };
    for (const Case& c : cases) {
        TileCells cells;
        const TilesetData tileset = makeTileset();
        BrushTarget target{cells, &tileset, layoutSpec(c.layout)};
        BrushEdit edit;
        ASSERT_TRUE(paintLine(target, BrushStamp::single(1), CellCoord{0, 0}, c.to, PaintOptions{}, edit));
        EXPECT_EQ(tilemapBrushRender(cells, c.region), c.golden) << (int)c.layout;
    }
}

// S106 R103: a Paint stroke joins two pointer samples with the layout's line (the Scene tool's
// paintPoint), so a sample far from the last leaves no cell between them unpainted
TEST(TilemapBrush, FarApartStrokeSamplesLeaveNoGap) {
    for (TileGridLayout layout : kLayouts) {
        const TileGridSpec spec = layoutSpec(layout);
        const CellCoord from{-3, 2}, to{14, -9};
        const std::vector<CellCoord> path = tilegrid::line(spec, from, to);
        ASSERT_FALSE(path.empty()) << (int)layout;
        EXPECT_EQ(path.front(), from) << (int)layout;
        EXPECT_EQ(path.back(), to) << (int)layout;
        for (size_t i = 1; i < path.size(); i++) {
            EXPECT_EQ(tilegrid::distance(spec, path[i - 1], path[i]), 1) << (int)layout << " step " << i;
        }
        TileCells cells;
        const TilesetData tileset = makeTileset();
        BrushTarget target{cells, &tileset, spec};
        BrushEdit edit;
        for (const CellCoord& cell : path) ASSERT_TRUE(paintStamp(target, BrushStamp::single(2), cell, PaintOptions{}, edit));
        EXPECT_EQ(edit.patch.changes().size(), path.size()) << (int)layout;
    }
}

TEST(TilemapBrush, EraseFollowsEachLayoutLine) {
    const TileGridSpec hex = layoutSpec(TileGridLayout::Hexagon);
    TileCells cells;
    const TilesetData tileset = makeTileset();
    BrushTarget target{cells, &tileset, hex};
    BrushEdit edit;
    ASSERT_TRUE(boxFill(target, BrushStamp::single(1), rectOf(0, 0, 1, 3), PaintOptions{}, edit));
    ASSERT_TRUE(eraseLine(target, CellCoord{0, 0}, CellCoord{1, 3}, edit));
    EXPECT_EQ(tilemapBrushRender(cells, rectOf(0, 0, 1, 3)), "1.\n1.\n.1\n.1");
}

TEST(TilemapBrush, FloodConnectsThroughEachLayoutsSides) {
    // A cells at (0,0), (-1,-1) and (1,1): the (-1,-1) cell is a side of (0,0) on a hexagon and on
    // a staggered diamond, a corner on the square layouts; (1,1) is connected on none of them
    const char* const squareGolden = "..0\n.1.\n0..";
    const char* const sidesGolden = "..0\n.1.\n1..";
    struct Case {
        TileGridLayout layout;
        const char* golden;
    };
    const Case cases[] = {
        {TileGridLayout::Rectangle, squareGolden},
        {TileGridLayout::Isometric, squareGolden},
        {TileGridLayout::IsometricStaggered, sidesGolden},
        {TileGridLayout::Hexagon, sidesGolden},
    };
    for (const Case& c : cases) {
        TileCells cells;
        const TilesetData tileset = makeTileset();
        BrushTarget target{cells, &tileset, layoutSpec(c.layout)};
        cells.setTile(CellCoord{0, 0}, 0);
        cells.setTile(CellCoord{-1, -1}, 0);
        cells.setTile(CellCoord{1, 1}, 0);
        BrushEdit edit;
        ASSERT_TRUE(floodFill(target, BrushStamp::single(1), CellCoord{0, 0}, FloodScope::Contiguous, PaintOptions{}, edit));
        EXPECT_EQ(tilemapBrushRender(cells, rectOf(-1, -1, 1, 1)), c.golden) << (int)c.layout;
    }
}

TEST(TilemapBrush, FloodEveryEqualCoversTheUsedRect) {
    TileCells cells;
    const TilesetData tileset = makeTileset();
    BrushTarget target{cells, &tileset, layoutSpec(TileGridLayout::Rectangle)};
    cells.setTile(CellCoord{0, 0}, 0);
    cells.setTile(CellCoord{3, 2}, 0);
    cells.setTile(CellCoord{2, 2}, 2);
    BrushEdit edit;
    ASSERT_TRUE(floodFill(target, BrushStamp::single(1), CellCoord{0, 0}, FloodScope::EveryEqual, PaintOptions{}, edit));
    EXPECT_EQ(tilemapBrushRender(cells, rectOf(0, 0, 3, 2)), "..21\n....\n1...");
}

TEST(TilemapBrush, FloodComparesTransformBits) {
    TileCells cells;
    const TilesetData tileset = makeTileset();
    BrushTarget target{cells, &tileset, layoutSpec(TileGridLayout::Rectangle)};
    cells.setTile(CellCoord{0, 0}, 0);
    cells.setTile(CellCoord{1, 0}, 0, TILE_FLIP_X);
    BrushEdit edit;
    ASSERT_TRUE(floodFill(target, BrushStamp::single(2), CellCoord{0, 0}, FloodScope::Contiguous, PaintOptions{}, edit));
    EXPECT_EQ(tilemapBrushRender(cells, rectOf(0, 0, 1, 0)), "20");
}

TEST(TilemapBrush, FloodEveryEqualOverTheLimitIsTyped) {
    TileCells cells;
    const TilesetData tileset = makeTileset();
    BrushTarget target{cells, &tileset, layoutSpec(TileGridLayout::Rectangle)};
    cells.setTile(CellCoord{0, 0}, 0);
    cells.setTile(CellCoord{2000, 1000}, 0);
    BrushEdit edit;
    EXPECT_FALSE(floodFill(target, BrushStamp::single(1), CellCoord{0, 0}, FloodScope::EveryEqual, PaintOptions{}, edit));
    EXPECT_EQ(edit.error.kind, "region_too_large");
}

TEST(TilemapBrush, ContiguousFloodStopsAtTheCellLimit) {
    // an empty store: the contiguous region is unbounded, so the bound is the only way out
    TileCells cells;
    const TilesetData tileset = makeTileset();
    BrushTarget target{cells, &tileset, layoutSpec(TileGridLayout::Rectangle)};
    BrushEdit edit;
    EXPECT_FALSE(floodFill(target, BrushStamp::single(1), CellCoord{0, 0}, FloodScope::Contiguous, PaintOptions{}, edit));
    EXPECT_EQ(edit.error.kind, "region_too_large");
    EXPECT_TRUE(cells.empty());
}

TEST(TilemapBrush, EraseVariantsEmptyTheirCells) {
    TileCells cells;
    const TilesetData tileset = makeTileset();
    BrushTarget target{cells, &tileset, layoutSpec(TileGridLayout::Rectangle)};
    BrushEdit edit;
    ASSERT_TRUE(boxFill(target, BrushStamp::single(0), rectOf(0, 0, 4, 2), PaintOptions{}, edit));
    ASSERT_TRUE(eraseCell(target, CellCoord{0, 0}, edit));
    ASSERT_TRUE(eraseBox(target, rectOf(3, 0, 4, 1), edit));
    ASSERT_TRUE(eraseFlood(target, CellCoord{0, 2}, FloodScope::Contiguous, edit));
    EXPECT_EQ(tilemapBrushRender(cells, rectOf(0, 0, 4, 2)), ".....\n.....\n.....");
}

TEST(TilemapBrush, PickGivesAOneCellStampWithoutTheLock) {
    TileCells cells;
    BrushTarget target{cells, nullptr, layoutSpec(TileGridLayout::Rectangle)};
    cells.setTile(CellCoord{2, 3}, 2, TILE_FLIP_Y | TILE_LOCK);
    const BrushStamp stamp = pick(target, CellCoord{2, 3});
    ASSERT_EQ(stamp.cells.size(), 1u);
    EXPECT_EQ(stamp.cells[0].x, 0);
    EXPECT_EQ(stamp.cells[0].y, 0);
    EXPECT_EQ(stamp.cells[0].tile, 2);
    EXPECT_EQ(stamp.cells[0].flags, TILE_FLIP_Y);
    EXPECT_TRUE(pick(target, CellCoord{0, 0}).empty());
}

TEST(TilemapBrush, RandomChoosesByTheHashOfSeedsAndCell) {
    TileCells cells, again, otherStroke;
    TilesetData tileset = makeTileset();
    tileset.tiles[2].probability = 0.0f;   // never chosen by the default weights
    BrushTarget target{cells, &tileset, layoutSpec(TileGridLayout::Rectangle), false, 7u};
    BrushTarget targetAgain{again, &tileset, layoutSpec(TileGridLayout::Rectangle), false, 7u};
    BrushTarget targetOther{otherStroke, &tileset, layoutSpec(TileGridLayout::Rectangle), false, 7u};
    std::vector<CellCoord> region;
    PixelProblem boxError;
    ASSERT_TRUE(boxCells(rectOf(0, 0, 7, 7), region, boxError));
    const std::vector<RandomEntry> entries = {{0}, {1}, {2}};
    BrushEdit edit, editAgain, editOther;
    ASSERT_TRUE(paintRandom(target, entries, 11u, region, PaintOptions{}, edit));
    ASSERT_TRUE(paintRandom(targetAgain, entries, 11u, region, PaintOptions{}, editAgain));
    ASSERT_TRUE(paintRandom(targetOther, entries, 12u, region, PaintOptions{}, editOther));
    EXPECT_EQ(cells, again);
    EXPECT_NE(cells, otherStroke) << "another stroke seed must change the choices";
    for (const CellCoord& cell : region) {
        const float weights[3] = {tileset.tiles[0].probability, tileset.tiles[1].probability, tileset.tiles[2].probability};
        const int picked = tileset::weightedPick(weights, 3, tileset::cellHash(7u, 11u, cell.x, cell.y));
        EXPECT_EQ(cellValueTile(cells.get(cell)), picked) << cell.x << "," << cell.y;
        EXPECT_NE(cellValueTile(cells.get(cell)), 2) << "the tile with probability 0 is never drawn";
    }
}

TEST(TilemapBrush, TerrainPaintSelectsTilesOnEveryLayout) {
    for (TileGridLayout layout : kLayouts) {
        const TileShape shape = layout == TileGridLayout::Hexagon ? TileShape::HexPointy : TileShape::Square;
        const TilesetData tileset = makeTerrainTileset(shape, TerrainMode::Sides);
        TileCells cells;
        BrushTarget target{cells, &tileset, layoutSpec(layout)};
        BrushEdit edit;
        const CellCoord painted[2] = {{0, 0}, {1, 0}};
        ASSERT_TRUE(paintTerrain(target, painted, 0, edit)) << edit.error.message;
        EXPECT_EQ(tilemapBrushRender(cells, rectOf(0, 0, 1, 0)), "00") << (int)layout;
        EXPECT_EQ(cells.getTerrain(CellCoord{1, 0}), 0);
    }
}

TEST(TilemapBrush, BadTerrainIndexIsATypedError) {
    const TilesetData tileset = makeTerrainTileset(TileShape::Square, TerrainMode::Sides);
    TileCells cells;
    BrushTarget target{cells, &tileset, layoutSpec(TileGridLayout::Rectangle)};
    BrushEdit edit;
    const CellCoord cell{0, 0};
    EXPECT_FALSE(paintTerrain(target, std::span<const CellCoord>(&cell, 1), 5, edit));
    EXPECT_EQ(edit.error.kind, "unknown_terrain");
}

TEST(TilemapBrush, DualGridTakesLogicalCellsForTerrainAndDisplayCellsForTiles) {
    const TilesetData tileset = makeTerrainTileset(TileShape::Square, TerrainMode::DualGrid);
    TileCells cells;
    BrushTarget target{cells, &tileset, layoutSpec(TileGridLayout::Rectangle), true};
    BrushEdit edit;
    const CellCoord logical{0, 0};
    ASSERT_TRUE(paintTerrain(target, std::span<const CellCoord>(&logical, 1), 0, edit)) << edit.error.message;
    // the plane holds the logical cell; the display tiles fall on the four cells around it
    EXPECT_EQ(cells.getTerrain(logical), 0);
    EXPECT_EQ(tilemapBrushRender(cells, rectOf(0, 0, 1, 1)), "00\n00");
    // a manual tile addresses a display cell and leaves the logical plane alone
    BrushEdit manual;
    const BrushStamp stamp{{{0, 0, 0, TILE_FLIP_X}, {5, 5, 0, TILE_FLIP_X}}, 6, 6};
    ASSERT_TRUE(paintStamp(target, stamp, logical, PaintOptions{}, manual));
    EXPECT_EQ(cells.getTerrain(logical), 0);
    EXPECT_EQ(cells.get(logical) & TILE_TRANSFORM_MASK, TILE_FLIP_X);
    EXPECT_EQ(cells.getTerrain(CellCoord{5, 5}), NO_TERRAIN);
    EXPECT_EQ(cells.get(CellCoord{5, 5}) & TILE_TRANSFORM_MASK, TILE_FLIP_X);
}

// R26: a tile over a terrain cell clears its terrain; keep_terrain keeps it and locks the cell; the
// solver leaves a locked cell alone on a refresh; erasing the tile clears the lock.
TEST(TilemapBrush, ManualTilesOverTerrainFollowR26) {
    const TilesetData tileset = makeTerrainTileset(TileShape::Square, TerrainMode::Sides);
    TileCells cells;
    BrushTarget target{cells, &tileset, layoutSpec(TileGridLayout::Rectangle)};
    BrushEdit terrainEdit;
    const CellCoord painted[3] = {{0, 0}, {1, 0}, {2, 0}};
    ASSERT_TRUE(paintTerrain(target, painted, 0, terrainEdit));
    ASSERT_EQ(tilemapBrushRender(cells, rectOf(0, 0, 2, 0)), "000");

    BrushEdit clearing;
    ASSERT_TRUE(paintStamp(target, BrushStamp::single(0, TILE_FLIP_Y), CellCoord{1, 0}, PaintOptions{}, clearing));
    EXPECT_EQ(cells.getTerrain(CellCoord{1, 0}), NO_TERRAIN) << "painted without Keep Terrain: the terrain goes";
    EXPECT_EQ(cells.get(CellCoord{1, 0}) & TILE_LOCK, 0u);

    PaintOptions keep;
    keep.keepTerrain = true;
    BrushEdit keeping;
    ASSERT_TRUE(paintStamp(target, BrushStamp::single(0, TILE_FLIP_Y), CellCoord{2, 0}, keep, keeping));
    EXPECT_EQ(cells.getTerrain(CellCoord{2, 0}), 0) << "Keep Terrain keeps the terrain";
    EXPECT_NE(cells.get(CellCoord{2, 0}) & TILE_LOCK, 0u) << "and locks the cell";

    // a refresh re-chooses terrain cells (flips cleared) but not the locked one
    BrushEdit refresh;
    ASSERT_TRUE(refreshTerrain(target, rectOf(0, 0, 2, 0), refresh));
    EXPECT_EQ(cells.get(CellCoord{2, 0}) & TILE_TRANSFORM_MASK, TILE_FLIP_Y);

    BrushEdit erase;
    ASSERT_TRUE(eraseCell(target, CellCoord{2, 0}, erase));
    EXPECT_EQ(cells.get(CellCoord{2, 0}), 0u) << "erasing clears the tile and the lock";
    EXPECT_EQ(cells.getTerrain(CellCoord{2, 0}), 0) << "the terrain stays (R26)";
}

TEST(TilemapBrush, CopyDeleteAndMoveASelection) {
    TileCells cells;
    const TilesetData tileset = makeTileset();
    BrushTarget target{cells, &tileset, layoutSpec(TileGridLayout::Rectangle)};
    cells.setTile(CellCoord{1, 1}, 1);
    cells.setTile(CellCoord{2, 1}, 2, TILE_FLIP_X);
    cells.setTile(CellCoord{2, 2}, 0);

    BrushStamp copied;
    PixelProblem copyError;
    ASSERT_TRUE(copyRect(target, rectOf(1, 1, 2, 2), copied, copyError));
    EXPECT_EQ(copied.width, 2);
    EXPECT_EQ(copied.height, 2);
    ASSERT_EQ(copied.cells.size(), 3u);
    EXPECT_EQ(copied.cells[0].x, 0);
    EXPECT_EQ(copied.cells[0].y, 0);
    EXPECT_EQ(copied.cells[0].tile, 1);
    EXPECT_EQ(copied.cells[1].flags, TILE_FLIP_X);

    // The empty corner of the copy must preserve the tile under it.
    cells.setTile(CellCoord{4, 1}, 1);
    BrushEdit paste;
    ASSERT_TRUE(paintStamp(target, copied, CellCoord{4, 0}, PaintOptions{}, paste));
    EXPECT_EQ(tilemapBrushRender(cells, rectOf(0, 0, 5, 2)), "..0...\n.12.10\n....12");

    BrushEdit move;
    ASSERT_TRUE(moveRect(target, rectOf(1, 1, 2, 2), CellCoord{0, 1}, move));
    EXPECT_EQ(tilemapBrushRender(cells, rectOf(0, 0, 5, 3)), "..0...\n.12...\n....10\n....12");

    BrushEdit erased;
    ASSERT_TRUE(deleteRect(target, rectOf(1, 2, 2, 3), erased));
    EXPECT_EQ(tilemapBrushRender(cells, rectOf(0, 0, 5, 3)), "......\n......\n....10\n....12");
}

TEST(TilemapBrush, MoveCarriesTheTerrainPlaneAndRefreshesAround) {
    const TilesetData tileset = makeTerrainTileset(TileShape::Square, TerrainMode::Sides);
    TileCells cells;
    BrushTarget target{cells, &tileset, layoutSpec(TileGridLayout::Rectangle)};
    BrushEdit painted;
    const CellCoord cell{0, 0};
    ASSERT_TRUE(paintTerrain(target, std::span<const CellCoord>(&cell, 1), 0, painted));
    BrushEdit move;
    ASSERT_TRUE(moveRect(target, rectOf(0, 0, 0, 0), CellCoord{3, 0}, move));
    EXPECT_EQ(cells.getTerrain(CellCoord{3, 0}), 0);
    EXPECT_EQ(cells.getTerrain(CellCoord{0, 0}), NO_TERRAIN);
    EXPECT_EQ(tilemapBrushRender(cells, rectOf(0, 0, 3, 0)), "...0");
}

TEST(TilemapBrush, LockedLinkedErrorNamesTheFix) {
    const PixelProblem error = lockedLinkedError();
    EXPECT_EQ(error.kind, "locked_linked");
    EXPECT_EQ(error.fix, "unlink the Grid or edit the source map");
}

// S106 R40, D11: on a layer with baked tiles, a painted cell's baked entries are replaced by the
// tile and an erased cell's removed, recorded beside the cells; other cells keep theirs
TEST(TilemapBrush, PaintAndEraseTakeTheBakedEntriesOfTheirCells) {
    TilesetData tileset = makeTileset();
    TileCells cells;
    TileEntries baked(8);
    TileEntry entry;
    entry.value = makeCellValue(2, 0);
    entry.offsetX = 3;
    entry.alpha = 200;
    const TileEntry one[] = {entry};
    for (const CellCoord& cell : {CellCoord{1, 1}, CellCoord{2, 1}, CellCoord{5, 5}, CellCoord{7, 1}}) baked.replaceAt(cell, one);
    const TileEntries before = baked;
    BrushTarget target{cells, &tileset, layoutSpec(TileGridLayout::Rectangle)};
    target.baked = &baked;
    BrushEdit edit;
    ASSERT_TRUE(paintStamp(target, BrushStamp::single(1), CellCoord{1, 1}, PaintOptions{}, edit));
    ASSERT_TRUE(eraseCell(target, CellCoord{2, 1}, edit));
    EXPECT_TRUE(baked.at(CellCoord{1, 1}).empty()) << "painting replaces the cell's baked entries";
    EXPECT_TRUE(baked.at(CellCoord{2, 1}).empty()) << "erasing removes them";
    EXPECT_EQ(baked.at(CellCoord{5, 5}).size(), 1u) << "a cell the stroke did not touch keeps its own";
    const std::vector<TileEntriesChange> changes = edit.baked.changes();
    ASSERT_EQ(changes.size(), 2u);
    EXPECT_TRUE(changes[0].cell == (CellCoord{1, 1}));
    EXPECT_EQ(changes[0].oldEntries.size(), 1u);
    EXPECT_TRUE(changes[0].newEntries.empty());
    // a move is not a paint: the selection's tiles move, the baked entries stay
    BrushEdit move;
    ASSERT_TRUE(moveRect(target, rectOf(1, 1, 1, 1), CellCoord{6, 0}, move));
    EXPECT_EQ(baked.at(CellCoord{7, 1}).size(), 1u);
    EXPECT_TRUE(move.baked.empty());
    move.patch.revert(cells);
    // the stroke undone in memory puts back exactly what it took
    edit.patch.revert(cells);
    edit.baked.revert(baked);
    EXPECT_TRUE(baked == before);
    EXPECT_TRUE(cells.empty());
}

// S106 R96, R4: the value brushes write the plane (D1) inside the bounds only, counting the rest
TEST(TilemapBrush, ValueBrushesStayInsideTheBoundsAndCountTheRest) {
    TileCells cells;
    TileLayerBounds bounds;
    bounds.bounded = true;
    bounds.cells = rectOf(0, 0, 3, 3);
    const ValueTarget target{cells, layoutSpec(TileGridLayout::Rectangle), bounds};
    BrushEdit edit;
    ValueWriteCount count;
    ASSERT_TRUE(boxValues(target, rectOf(-2, 0, 1, 1), 1, edit, &count));
    EXPECT_EQ(count.written, 4u);
    EXPECT_EQ(count.clipped, 4u) << "R4: the cells left of the Level are dropped and counted";
    EXPECT_EQ(cells.getTerrainValue(CellCoord{0, 0}), 1);
    EXPECT_EQ(cells.getTerrainValue(CellCoord{-1, 0}), 0);
    EXPECT_EQ(cells.cellCount(), 0u) << "values hold no tiles";
    // the line, the flood of the empty cells inside the bounds, the pick
    ASSERT_TRUE(lineValues(target, CellCoord{0, 3}, CellCoord{3, 3}, 2, edit));
    EXPECT_EQ(pickValue(target, CellCoord{3, 3}), 2);
    EXPECT_EQ(pickValue(target, CellCoord{9, 9}), 0) << "outside the bounds reads 0";
    std::vector<CellCoord> flood;
    PixelProblem error;
    ASSERT_TRUE(floodValueCells(target, CellCoord{3, 0}, flood, error));
    EXPECT_EQ(flood.size(), 16u - 4u - 4u) << "the empty cells of the Level, not past it";
    ASSERT_TRUE(floodValues(target, CellCoord{3, 0}, 0, edit));
    BrushEdit bad;
    EXPECT_FALSE(writeValueCells(target, std::vector<CellCoord>{CellCoord{0, 0}}, 255, bad));
    EXPECT_EQ(bad.error.kind, "unknown_value");
    // unbounded: an empty start floods past the region limit, typed
    const ValueTarget open{cells, layoutSpec(TileGridLayout::Rectangle), TileLayerBounds()};
    EXPECT_FALSE(floodValueCells(open, CellCoord{100, 100}, flood, error));
    EXPECT_EQ(error.kind, "region_too_large");
    // the stroke reverts exactly
    edit.patch.revert(cells);
    EXPECT_TRUE(cells.usedRectWithTerrain().isEmpty());
}

namespace {

    // a resolved tileset of the brush tiles (0, 1, 2) on one page, for the chunk builder alone
    std::shared_ptr<TilesetRuntime> brushRuntime() {
        auto data = std::make_shared<TilesetData>(makeTileset());
        data->tileWidth = 1;
        data->tileHeight = 1;
        auto runtime = std::make_shared<TilesetRuntime>();
        runtime->data = data;
        runtime->pages = {"brush.png"};
        runtime->tiles.assign(3, TileRenderInfo());
        for (int i = 0; i < 3; i++) {
            TileRenderInfo& info = runtime->tiles[(size_t)i];
            info.valid = true;
            info.u0 = (float)i / 3.0f;
            info.u1 = (float)(i + 1) / 3.0f;
            info.v1 = 1.0f;
            info.x1 = 1.0f;
            info.y1 = 1.0f;
            info.width = 1;
            info.height = 1;
        }
        return runtime;
    }

    size_t drawnInstances(const TileCells& cells, const TilesetRuntime& runtime, const TileEntries& entries) {
        TilemapChunkParams params;
        params.cells = &cells;
        params.grid.cellWidth = 1.0;
        params.grid.cellHeight = 1.0;
        params.tileset = &runtime;
        params.entries = &entries;
        params.cellsHideEntries = true;
        SpriteInstanceBatch batch;
        TilemapChunkBuild build;
        tilechunk::build(params, ChunkCoord{0, 0}, batch, build);
        return batch.getCount();
    }

}

// S106 AC9, R26, R42: a tile the brush paints on a Rule layer's cell hides the generated tiles
// anchored there, which stay stored; erasing it shows them again. Undo restores the painted cell.
TEST(TilemapBrush, APaintedTileHidesTheCellsGeneratedTilesAndErasingShowsThem) {
    TileRulesData rules;
    std::vector<TilesetProblem> problems;
    ASSERT_TRUE(tilerules::parse(R"({"version": 1, "name": "brush", "next_value": 2, "next_id": 2,
        "values": [{"value": 1, "name": "Solid"}],
        "layers": [{"name": "Walls", "groups": [{"name": "Ground", "rules": [
            {"id": 0, "salt": 7, "pattern": ["Solid"], "tiles": [1], "stop": false},
            {"id": 1, "salt": 9, "pattern": ["Solid"], "tiles": [0]}]}]}]})", rules, problems));
    const std::shared_ptr<TilesetRuntime> runtime = brushRuntime();
    TileCells values(8);
    for (int x = 0; x < 3; x++) values.setTerrainValue(CellCoord{x, 1}, 1);
    TileEntries generated(8);
    const tilerules::SolveContext context{rules, 0, *runtime->data};
    ASSERT_TRUE(tilerules::solve(values, context, rectOf(0, 0, 7, 7), generated));
    ASSERT_EQ(generated.at(CellCoord{1, 1}).size(), 2u) << "two rules drew the cell";

    TileCells walls(8);
    EXPECT_EQ(drawnInstances(walls, *runtime, generated), 6u) << "three cells, two tiles each";
    BrushTarget target{walls, runtime->data.get(), layoutSpec(TileGridLayout::Rectangle)};
    BrushEdit stroke;
    ASSERT_TRUE(paintStamp(target, BrushStamp::single(2), CellCoord{1, 1}, PaintOptions{}, stroke));
    EXPECT_EQ(drawnInstances(walls, *runtime, generated), 5u) << "the painted tile alone in its cell";
    EXPECT_EQ(generated.at(CellCoord{1, 1}).size(), 2u) << "the generated tiles stay stored, hidden";
    BrushEdit erase;
    ASSERT_TRUE(eraseCell(target, CellCoord{1, 1}, erase));
    EXPECT_EQ(drawnInstances(walls, *runtime, generated), 6u) << "erased: they show again";
    erase.patch.revert(walls);
    EXPECT_EQ(walls.getTile(CellCoord{1, 1}), 2) << "the erase undone puts the override back";
}

TEST(TilemapBrush, SameOperationGivesIdenticalCellsTwice) {
    const auto run = [] {
        TileCells cells;
        const TilesetData tileset = makeTileset();
        BrushTarget target{cells, &tileset, layoutSpec(TileGridLayout::Hexagon), false, 3u};
        BrushEdit edit;
        boxFill(target, BrushStamp::single(0), rectOf(0, 0, 9, 9), PaintOptions{}, edit);
        const std::vector<RandomEntry> entries = {{1, 2.0f}, {2, 1.0f}};
        std::vector<CellCoord> region;
        PixelProblem boxError;
        boxCells(rectOf(2, 2, 6, 6), region, boxError);
        paintRandom(target, entries, 42u, region, PaintOptions{}, edit);
        floodFill(target, BrushStamp::single(2), CellCoord{0, 0}, FloodScope::Contiguous, PaintOptions{}, edit);
        return std::make_pair(cells, edit.patch.changes());
    };
    const auto first = run();
    const auto second = run();
    EXPECT_EQ(first.first, second.first);
    ASSERT_EQ(first.second.size(), second.second.size());
    for (size_t i = 0; i < first.second.size(); i++) {
        EXPECT_EQ(first.second[i].cell, second.second[i].cell) << "patches agree in order too: " << i;
        EXPECT_EQ(first.second[i].newValue, second.second[i].newValue) << i;
    }
}

namespace {

    using BrushJson = nlohmann::json;

    uint32_t identityFlips(const BrushJson& value) {
        uint32_t flags = 0;
        if (!value.is_string()) return flags;
        for (char c : value.get<std::string>()) flags |= c == 'x' ? TILE_FLIP_X : c == 'y' ? TILE_FLIP_Y : c == 't' ? TILE_TRANSPOSE : 0u;
        return flags;
    }

    CellCoord identityCell(const BrushJson& value) {
        return CellCoord{value[0].get<int32_t>(), value[1].get<int32_t>()};
    }

    // one edit_tilemap op through the brush, as TilemapGridTools.cpp's runOp calls it
    bool identityOp(const BrushTarget& target, const BrushJson& op, BrushEdit& edit) {
        const std::string kind = op["op"].get<std::string>();
        const PaintOptions options{};
        const auto box = [&] { return CellRect::of(identityCell(op["from"]), identityCell(op.value("to", op["from"]))); };
        if (kind == "fill") return boxFill(target, BrushStamp::single(op["tile"].get<int32_t>(), identityFlips(op.value("flip", BrushJson()))), box(), options, edit);
        if (kind == "line") {
            return paintLine(target, BrushStamp::single(op["tile"].get<int32_t>(), identityFlips(op.value("flip", BrushJson()))), identityCell(op["from"]),
                             identityCell(op["to"]), options, edit);
        }
        if (kind == "flood") {
            return floodFill(target, BrushStamp::single(op["tile"].get<int32_t>(), identityFlips(op.value("flip", BrushJson()))), identityCell(op["at"]),
                             FloodScope::Contiguous, options, edit);
        }
        if (kind == "erase") return eraseBox(target, box(), edit);
        if (kind == "set") {
            for (const BrushJson& item : op["cells"]) {
                const CellCoord cell = identityCell(item);
                const bool ok = item[2].is_null() ? eraseCell(target, cell, edit)
                                                  : paintStamp(target, BrushStamp::single(item[2].get<int32_t>(), item.size() > 3 ? identityFlips(item[3]) : 0u),
                                                               cell, options, edit);
                if (!ok) return false;
            }
            return true;
        }
        if (kind == "random") {
            std::vector<RandomEntry> entries;
            for (const BrushJson& item : op["tiles"]) {
                RandomEntry entry;
                entry.tile = (item.is_object() ? item["tile"] : item).get<int32_t>();
                if (item.is_object() && item.contains("weight")) entry.weight = item["weight"].get<float>();
                entries.push_back(entry);
            }
            std::vector<CellCoord> cells;
            PixelProblem error;
            if (!boxCells(box(), cells, error)) return false;
            return paintRandom(target, entries, op.value("seed", 0u), cells, options, edit);
        }
        ADD_FAILURE() << "the identity golden has an op this test does not replay: " << kind;
        return false;
    }

}

// AC6: the ops edit_tilemap takes, through the brush, give the golden cells on every layout; the
// MCP test (test_tilemap_grid.py::test_brush_identity) sends the same ops through edit_tilemap and
// compares with the same golden, so the two paths give identical cells
TEST(TilemapBrush, McpOpsGiveTheGoldenCells) {
    std::ifstream file(fs::path(JASPER_TEST_REPO_DIR) / "editor/tests/fixtures/tilemaps/brush_identity.json");
    ASSERT_TRUE(file.good());
    const BrushJson golden = BrushJson::parse(file);
    TilesetData tileset;
    for (int i = 0; i < 16; i++) tileset.addTile(0, i % 4, i / 4);
    const std::pair<const char*, TileGridLayout> layouts[] = {{"rectangle", TileGridLayout::Rectangle}, {"isometric", TileGridLayout::Isometric},
                                                              {"isometric_staggered", TileGridLayout::IsometricStaggered}, {"hexagon", TileGridLayout::Hexagon}};
    BrushJson actual = BrushJson::object();
    for (const auto& [name, layout] : layouts) {
        TileCells cells;
        BrushTarget target{cells, &tileset, layoutSpec(layout)};
        BrushEdit edit;
        for (const BrushJson& op : golden["ops"]) ASSERT_TRUE(identityOp(target, op, edit)) << name << " " << op.dump() << ": " << edit.error.message;
        std::vector<std::array<int64_t, 4>> list;
        cells.forEachUsed([&](CellCoord cell, uint32_t value, uint8_t) {
            if (!cellValueEmpty(value)) list.push_back({cell.x, cell.y, cellValueTile(value), cellValueFlags(value) & (TILE_FLIP_X | TILE_FLIP_Y | TILE_TRANSPOSE)});
        });
        std::sort(list.begin(), list.end());
        actual[name] = list;
    }
    EXPECT_EQ(actual, golden["cells"]) << "the brush's cells (paste as \"cells\" after checking them): " << actual.dump();
}

namespace {

    class TilemapBrushProjectTest : public ::testing::Test {
    protected:
        jasperengine::test::TestTempDir dir{"tilemap-brush"};
        std::unique_ptr<Project> project;
        SceneProject* scene = nullptr;
        uint32_t sceneId = 0;
        Entity layerEntity = NULL_ENTITY;

        void SetUp() override {
            fs::copy(fs::path(JASPER_TEST_REPO_DIR) / "tools/fixtures/prefab-runtime", dir.path(), fs::copy_options::recursive | fs::copy_options::overwrite_existing);
            project = std::make_unique<Project>();
            project->setSkipProjectLock(true);
            ASSERT_TRUE(project->loadProject(dir.path(), false));
            for (SceneProject& candidate : project->getScenes()) {
                if (!candidate.filepath.empty() && !candidate.scene) project->loadScene(candidate.filepath, false, false, true);
            }
            for (SceneProject& candidate : project->getScenes()) {
                if (candidate.scene && candidate.name == "Main Scene") scene = &candidate;
            }
            ASSERT_NE(scene, nullptr);
            sceneId = scene->id;
            project->setSelectedSceneId(sceneId);
            layerEntity = scene->scene->createEntity();
            scene->scene->addComponent<TilemapLayerComponent>(layerEntity, TilemapLayerComponent{});
            scene->isModified = false;
        }
        void TearDown() override {
            if (project) jasperengine::editor::test::closeProject(*project);
        }
    };

}

TEST_F(TilemapBrushProjectTest, OneUndoRestoresEveryCellExactly) {
    TilemapLayerComponent& layer = scene->scene->getComponent<TilemapLayerComponent>(layerEntity);
    layer.cells.edit().setTile(CellCoord{5, 5}, 2, TILE_FLIP_X | TILE_LOCK);
    const TileCells before = layer.cells.read();

    TilesetData tileset = makeTerrainTileset(TileShape::Square, TerrainMode::Sides);
    tileset.addTile(0, 1, 0);
    BrushTarget target{layer.cells.edit(), &tileset, layoutSpec(TileGridLayout::Rectangle)};
    BrushEdit edit;
    ASSERT_TRUE(boxFill(target, BrushStamp::single(1), rectOf(-2, -2, 7, 7), PaintOptions{}, edit));
    const CellCoord terrainCell{0, 0};
    ASSERT_TRUE(paintTerrain(target, std::span<const CellCoord>(&terrainCell, 1), 0, edit));
    ASSERT_NE(layer.cells.read(), before);
    const TileCells after = layer.cells.read();

    CommandHistory* history = CommandHandle::get(sceneId);
    const size_t position = history->position();
    ASSERT_TRUE(history->addCommand(new TilemapCellsCmd(project.get(), sceneId, layerEntity, edit.patch.changes(), "Paint Tiles")));
    EXPECT_TRUE(scene->isModified);
    EXPECT_EQ(history->position(), position + 1);

    ASSERT_TRUE(history->undo());
    EXPECT_EQ(layer.cells.read(), before);
    EXPECT_EQ(layer.cells.read().get(CellCoord{5, 5}), makeCellValue(2, TILE_FLIP_X | TILE_LOCK));
    ASSERT_TRUE(history->redo());
    EXPECT_EQ(layer.cells.read(), after);
}

// S106 AC9, D11: one TilemapCellsCmd holds a stroke's tiles, the baked entries it took and another
// layer's values; one undo restores all three exactly, redo the stroke's result
TEST_F(TilemapBrushProjectTest, OneUndoRestoresCellsValuesAndBakedEntriesExactly) {
    const Entity valuesEntity = scene->scene->createEntity();
    TilemapLayerComponent valuesComponent;
    valuesComponent.tileRules = AssetRef("rules/brush.tilerules");
    scene->scene->addComponent<TilemapLayerComponent>(valuesEntity, valuesComponent);
    TilemapLayerComponent& layer = scene->scene->getComponent<TilemapLayerComponent>(layerEntity);
    TilemapLayerComponent& values = scene->scene->getComponent<TilemapLayerComponent>(valuesEntity);
    TileEntry entry;
    entry.value = makeCellValue(2, TILE_FLIP_X);
    entry.offsetY = -4;
    entry.alpha = 90;
    const TileEntry one[] = {entry};
    layer.bakedTiles.edit().replaceAt(CellCoord{0, 0}, one);
    layer.bakedTiles.edit().replaceAt(CellCoord{4, 0}, one);
    values.cells.edit().setTerrainValue(CellCoord{1, 1}, 3);
    const TileCells cellsBefore = layer.cells.read();
    const TileEntries bakedBefore = layer.bakedTiles.read();
    const TileCells valuesBefore = values.cells.read();

    TilesetData tileset = makeTileset();
    BrushTarget target{layer.cells.edit(), &tileset, layoutSpec(TileGridLayout::Rectangle)};
    target.baked = &layer.bakedTiles.edit();
    BrushEdit tiles;
    ASSERT_TRUE(boxFill(target, BrushStamp::single(1), rectOf(0, 0, 2, 0), PaintOptions{}, tiles));
    BrushEdit valueStroke;
    const ValueTarget valueTarget{values.cells.edit(), layoutSpec(TileGridLayout::Rectangle), TileLayerBounds()};
    ASSERT_TRUE(boxValues(valueTarget, rectOf(-1, -1, 3, 1), 2, valueStroke));
    const TileCells cellsAfter = layer.cells.read();
    const TileEntries bakedAfter = layer.bakedTiles.read();
    const TileCells valuesAfter = values.cells.read();
    ASSERT_TRUE(layer.bakedTiles.read().at(CellCoord{0, 0}).empty());

    std::vector<TilemapCellsCmd::LayerChanges> changes;
    changes.push_back(TilemapCellsCmd::LayerChanges{layerEntity, tiles.patch.changes(), tiles.baked.changes()});
    changes.push_back(TilemapCellsCmd::LayerChanges{valuesEntity, valueStroke.patch.changes(), {}});
    CommandHistory* history = CommandHandle::get(sceneId);
    const size_t position = history->position();
    ASSERT_TRUE(history->addCommand(new TilemapCellsCmd(project.get(), sceneId, std::move(changes), "Paint Tiles")));
    EXPECT_EQ(history->position(), position + 1) << "one step";

    ASSERT_TRUE(history->undo());
    TilemapLayerComponent& undone = scene->scene->getComponent<TilemapLayerComponent>(layerEntity);
    EXPECT_EQ(undone.cells.read(), cellsBefore);
    EXPECT_TRUE(undone.bakedTiles.read() == bakedBefore) << "the baked entries come back, offsets and alpha included";
    EXPECT_EQ(scene->scene->getComponent<TilemapLayerComponent>(valuesEntity).cells.read(), valuesBefore);
    ASSERT_TRUE(history->redo());
    EXPECT_EQ(undone.cells.read(), cellsAfter);
    EXPECT_TRUE(undone.bakedTiles.read() == bakedAfter);
    EXPECT_EQ(scene->scene->getComponent<TilemapLayerComponent>(valuesEntity).cells.read(), valuesAfter);
}

TEST_F(TilemapBrushProjectTest, EmptyPatchIsNoOp) {
    TilemapCellsCmd command(project.get(), sceneId, layerEntity, {}, "Paint Tiles");
    EXPECT_TRUE(command.isNoOp());
    EXPECT_FALSE(command.affectsStructure());
    EXPECT_EQ(command.describe(), "Paint Tiles");
    EXPECT_TRUE(command.execute());
}

TEST_F(TilemapBrushProjectTest, HundredThousandCellFloodPatchIsCounted) {
    TilemapLayerComponent& layer = scene->scene->getComponent<TilemapLayerComponent>(layerEntity);
    TileCells& cells = layer.cells.edit();
    for (int y = 0; y < 1000; y++) {
        for (int x = 0; x < 100; x++) cells.setTile(CellCoord{x, y}, 0);
    }
    TilesetData tileset = makeTileset();
    BrushTarget target{cells, &tileset, layoutSpec(TileGridLayout::Rectangle)};
    BrushEdit edit;
    const auto start = std::chrono::steady_clock::now();
    ASSERT_TRUE(floodFill(target, BrushStamp::single(1), CellCoord{0, 0}, FloodScope::Contiguous, PaintOptions{}, edit));
    const std::vector<TileCellChange> changes = edit.patch.changes();
    const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
    EXPECT_EQ(changes.size(), 100000u);
    TilemapCellsCmd command(project.get(), sceneId, layerEntity, changes, "Flood Fill");
    const size_t bytes = command.memoryBytes();
    EXPECT_GE(bytes, 100000u * sizeof(TileCellChange));
    std::printf("[bench] TilemapBrush flood 100000 cells: %.1f ms, undo patch %zu bytes\n", ms, bytes);
    // R61: 100,000-cell flood with undo within 20 ms on the benchmark server only
    const double slack = jasperengine::editor::test::perfSlack();
    if (slack > 0.0) {
        EXPECT_LT(ms, 20.0 * slack);
    }
}

}  // namespace TilemapBrushTest_cpp
