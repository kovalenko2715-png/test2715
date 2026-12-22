// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

// The Tile Palette's layers list and the choices made from it (docs/specs/S106-level-design.md R95,
// R99): the draw order rows are listed in, the Order in Layer a drag gives, the Alt+click choice of
// the topmost visible, unlocked layer with something under the pointer; and Create Tilemap's
// prefilled tile size (R94).

#include "tilemap/CreateTilemap.h"
#include "tilemap/TileLayerList.h"

#include "tilemap/TileCells.h"

#include <gtest/gtest.h>

#include <cstdint>
#include <string>
#include <vector>

namespace TileLayerListTest_cpp {

using namespace jasperengine;
using namespace jasperengine::editor::tilemap;

TEST(TileLayerList, RowsRunTopFirstAndTheLaterOfEqualOrdersIsOnTop) {
    const std::vector<int32_t> orders = {0, 2, 1, 2, -1};
    EXPECT_EQ(topFirst(orders), (std::vector<size_t>{3, 1, 2, 0, 4}));
    EXPECT_TRUE(topFirst(std::vector<int32_t>{}).empty());
}

TEST(TileLayerList, DragRenumbersFromTheLowestOrder) {
    // bottom first: the top layer (order 5) dropped on the bottom one takes its place, below it
    EXPECT_EQ(reorderedOrders(std::vector<int32_t>{3, 4, 5}, 2, 0), (std::vector<int32_t>{4, 5, 3}));
    // the bottom one dropped on the top one goes above everything
    EXPECT_EQ(reorderedOrders(std::vector<int32_t>{0, 1, 2}, 0, 2), (std::vector<int32_t>{2, 0, 1}));
    // gaps and ties are closed in steps of one from the lowest
    EXPECT_EQ(reorderedOrders(std::vector<int32_t>{-2, 7, 7}, 1, 2), (std::vector<int32_t>{-2, 0, -1}));
    // a row onto itself, or out of range: unchanged
    EXPECT_EQ(reorderedOrders(std::vector<int32_t>{0, 1}, 1, 1), (std::vector<int32_t>{0, 1}));
    EXPECT_EQ(reorderedOrders(std::vector<int32_t>{0, 1}, 3, 0), (std::vector<int32_t>{0, 1}));
}

TEST(TileLayerList, AltClickTakesTheTopmostVisibleUnlockedLayerWithSomethingThere) {
    LayerProbe empty;
    LayerProbe painted;
    painted.occupied = true;
    LayerProbe hidden = painted;
    hidden.hidden = true;
    LayerProbe locked = painted;
    locked.locked = true;
    EXPECT_EQ(topmostPickable(std::vector<LayerProbe>{empty, painted, painted}), 1);
    EXPECT_EQ(topmostPickable(std::vector<LayerProbe>{hidden, locked, painted}), 2);
    EXPECT_EQ(topmostPickable(std::vector<LayerProbe>{hidden, locked, empty}), -1);
    EXPECT_EQ(topmostPickable(std::vector<LayerProbe>{}), -1);
}

TEST(TileLayerList, ACellHoldsATileOrATerrain) {
    TileCells cells;
    cells.setTile(CellCoord{2, 3}, 5, TILE_FLIP_X);
    cells.setTerrainValue(CellCoord{-4, 1}, 1);
    EXPECT_TRUE(cellOccupied(cells, CellCoord{0, 0}, CellCoord{2, 3}));
    EXPECT_TRUE(cellOccupied(cells, CellCoord{-4, 1}, CellCoord{9, 9}));
    EXPECT_FALSE(cellOccupied(cells, CellCoord{2, 3}, CellCoord{-4, 1}));
}

TEST(CreateTilemap, TileSizeComesFromTheSpriteModeThenTheNameThenSixteen) {
    const TileSizeGuess grid = guessTileSize(64, 48, 8, 12, 16, 16);
    EXPECT_EQ(grid.width, 8);
    EXPECT_EQ(grid.height, 12);
    EXPECT_STREQ(grid.from, "sprite_mode");
    const TileSizeGuess named = guessTileSize(64, 48, 0, 0, 32, 24);
    EXPECT_EQ(named.width, 32);
    EXPECT_EQ(named.height, 24);
    EXPECT_STREQ(named.from, "file_name");
    const TileSizeGuess sixteen = guessTileSize(128, 64, 0, 0, 0, 0);
    EXPECT_EQ(sixteen.width, 16);
    EXPECT_EQ(sixteen.height, 16);
    EXPECT_STREQ(sixteen.from, "default");
    // 16 does not divide 40 x 24: the largest square that does
    const TileSizeGuess image = guessTileSize(40, 24, 0, 0, 0, 0);
    EXPECT_EQ(image.width, 8);
    EXPECT_EQ(image.height, 8);
    EXPECT_STREQ(image.from, "image");
}

}  // namespace TileLayerListTest_cpp
