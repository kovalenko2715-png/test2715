// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

// The CPU composite (docs/specs/S50-grid-tilemap.md R76, R8, R83): placement, flips, transpose,
// painter's order and alpha over against golden images worked out by hand from the rules. A 2x2 or
// 2x3 atlas of letters stands in for pixels: each letter is a distinct opaque colour, '.' is
// transparent; golden rows read top to bottom.

#include "tilemap/TilemapComposite.h"

#include "tilemap/TileEntries.h"

#include <gtest/gtest.h>

#include <optional>
#include <string>
#include <vector>

namespace TilemapCompositeTest_cpp {

using namespace jasperengine;
using namespace jasperengine::editor::tilemap;
using jasperengine::editor::pixelart::PixelRgba;

namespace {

    PixelRgba letter(char c) {
        return c == '.' ? PixelRgba{0, 0, 0, 0} : PixelRgba{(uint8_t)c, 0, 0, 255};
    }

    // a page from rows of letters (top row first)
    PixelImage pageOf(const std::vector<std::string>& rows) {
        PixelImage image((int)rows.front().size(), (int)rows.size());
        for (int y = 0; y < image.height(); y++) {
            for (int x = 0; x < image.width(); x++) image.set(x, y, letter(rows[(size_t)y][(size_t)x]));
        }
        return image;
    }

    std::vector<std::string> rowsOf(const PixelImage& image) {
        std::vector<std::string> rows;
        for (int y = 0; y < image.height(); y++) {
            std::string row;
            for (int x = 0; x < image.width(); x++) {
                const PixelRgba pixel = image.at(x, y);
                row += pixel[3] == 0 ? '.' : (char)pixel[0];
            }
            rows.push_back(row);
        }
        return rows;
    }

    // one texture page holding `page` cut into tiles of `tileW` x `tileH`, one per column;
    // tiles get ids 0, 1, ... left to right
    struct TilemapCompositeFixture {
        PixelImage page;
        TilesetRuntime runtime;
        TilesetPagePixels pixels;

        TilemapCompositeFixture(const std::vector<std::string>& rows, int tileW, int tileH, int tiles):
            page(pageOf(rows)),
            pixels([this](const std::string&, std::string*) -> std::optional<PixelImage> { return page; }) {
            auto data = std::make_shared<TilesetData>();
            data->tileWidth = tileW;
            data->tileHeight = tileH;
            runtime.pages = {"atlas.png"};
            runtime.pageWidths = {page.width()};
            runtime.pageHeights = {page.height()};
            runtime.tiles.resize((size_t)tiles);
            for (int i = 0; i < tiles; i++) {
                data->addTile(0, i, 0);
                TileRenderInfo& info = runtime.tiles[(size_t)i];
                info.valid = true;
                info.width = tileW;
                info.height = tileH;
                info.x1 = (float)tileW;
                info.y1 = (float)tileH;
                info.u0 = (float)(i * tileW) / (float)page.width();
                info.u1 = (float)((i + 1) * tileW) / (float)page.width();
                info.v1 = (float)tileH / (float)page.height();
            }
            runtime.data = data;
        }
    };

    CompositeParams baseParams(const TileCells& cells, const TilemapCompositeFixture& fixture, TileGridLayout layout, int cellW, int cellH) {
        CompositeParams params;
        params.cells = &cells;
        params.tileset = &fixture.runtime;
        params.grid.layout = layout;
        params.grid.cellWidth = cellW;
        params.grid.cellHeight = cellH;
        return params;
    }

    std::vector<std::string> compositeRows(CompositeParams params, TilemapCompositeFixture& fixture, int& originX, int& originY) {
        CompositeResult result;
        PixelProblem error;
        EXPECT_TRUE(compositeLayer(params, fixture.pixels, result, error)) << error.message;
        originX = result.originX;
        originY = result.originY;
        return rowsOf(result.image);
    }

}

// Tile "ABCD" as [A B / C D] (A top-left), one rectangle cell at the origin: the eight transform
// combinations, in Tiled's order (transpose first, then flip X, then flip Y).
TEST(TilemapComposite, FlipsAndTransposeFollowTiledsOrder) {
    struct Case {
        uint32_t flags;
        std::vector<std::string> golden;
    };
    const Case cases[] = {
        {0u, {"AB", "CD"}},
        {TILE_FLIP_X, {"BA", "DC"}},
        {TILE_FLIP_Y, {"CD", "AB"}},
        {TILE_FLIP_X | TILE_FLIP_Y, {"DC", "BA"}},
        // transpose: (x, y) -> (y, x): [A C / B D]; the flips then mirror that image
        {TILE_TRANSPOSE, {"AC", "BD"}},
        {TILE_TRANSPOSE | TILE_FLIP_X, {"CA", "DB"}},
        {TILE_TRANSPOSE | TILE_FLIP_Y, {"BD", "AC"}},
        {TILE_TRANSPOSE | TILE_FLIP_X | TILE_FLIP_Y, {"DB", "CA"}},
    };
    for (const Case& c : cases) {
        TilemapCompositeFixture fixture({"AB", "CD"}, 2, 2, 1);
        TileCells cells;
        cells.setTile(CellCoord{0, 0}, 0, c.flags);
        CompositeParams params = baseParams(cells, fixture, TileGridLayout::Rectangle, 2, 2);
        params.region = CellRect::of(CellCoord{0, 0}, CellCoord{0, 0});
        int ox, oy;
        EXPECT_EQ(compositeRows(params, fixture, ox, oy), c.golden) << c.flags;
    }
}

TEST(TilemapComposite, RectangleAnchorsBottomLeftAndCoversEmptyCells) {
    TilemapCompositeFixture fixture({"AB", "CD"}, 2, 2, 1);
    TileCells cells;
    cells.setTile(CellCoord{1, 0}, 0);
    CompositeParams params = baseParams(cells, fixture, TileGridLayout::Rectangle, 2, 2);
    params.region = CellRect::of(CellCoord{0, 0}, CellCoord{1, 1});
    int ox, oy;
    // the region is 2 x 2 cells: the bottom-right cell holds the tile, the rest is empty
    EXPECT_EQ(compositeRows(params, fixture, ox, oy), (std::vector<std::string>{"....", "....", "..AB", "..CD"}));
    EXPECT_EQ(ox, 0);
    EXPECT_EQ(oy, 4);
}

// R8: a tile larger than its cell stands on the cell's bottom-left corner and reaches up over the
// row above; the painter's order (rows from the top) draws it over that row, and alpha over keeps
// the row's pixels where its image is transparent
TEST(TilemapComposite, TallTileOverlapsTheRowAboveInThePaintersOrder) {
    // tile 0: 2x3 with a transparent top row; tile 1: 2x3 fully opaque with one letter
    TilemapCompositeFixture fixture({"..xx", "AByy", "CDyy"}, 2, 3, 2);
    TileCells cells;
    cells.setTile(CellCoord{0, 0}, 0);
    cells.setTile(CellCoord{0, 1}, 1);
    CompositeParams params = baseParams(cells, fixture, TileGridLayout::Rectangle, 2, 2);
    params.region = CellRect::of(CellCoord{0, 0}, CellCoord{0, 1});
    int ox, oy;
    // cell (0,1) stands at y 2..5: its 3 rows from the top; tile 0 at y 0..3 is drawn after it, so
    // its opaque rows AB / CD cover y 0..2 and its transparent top row leaves y 2..3 showing tile 1
    EXPECT_EQ(compositeRows(params, fixture, ox, oy),
              (std::vector<std::string>{"xx", "yy", "yy", "AB", "CD"}));
    EXPECT_EQ(oy, 5);
}

TEST(TilemapComposite, IsometricAnchorsTheImageAtTheBottomVertexCentre) {
    TilemapCompositeFixture fixture({"AB", "CD"}, 2, 2, 1);
    TileCells cells;
    cells.setTile(CellCoord{0, 0}, 0);
    CompositeParams params = baseParams(cells, fixture, TileGridLayout::Isometric, 4, 2);
    params.region = CellRect::of(CellCoord{0, 0}, CellCoord{0, 0});
    int ox, oy;
    // the diamond of cell (0, 0) spans x -2..2, y 0..2; the image is centred on x 0 at y 0
    EXPECT_EQ(compositeRows(params, fixture, ox, oy), (std::vector<std::string>{".AB.", ".CD."}));
    EXPECT_EQ(ox, -2);
    EXPECT_EQ(oy, 2);
}

TEST(TilemapComposite, TileOffsetAndTileAnchorMoveTheImage) {
    TilemapCompositeFixture fixture({"AB", "CD"}, 2, 2, 1);
    fixture.runtime.tiles[0].offsetX = 1;
    fixture.runtime.tiles[0].offsetY = 1;
    TileCells cells;
    cells.setTile(CellCoord{0, 0}, 0);
    CompositeParams params = baseParams(cells, fixture, TileGridLayout::Rectangle, 4, 4);
    params.tileAnchorX = 0.25;   // one pixel right of the offset above, in cells of 4 pixels
    params.region = CellRect::of(CellCoord{0, 0}, CellCoord{0, 0});
    int ox, oy;
    EXPECT_EQ(compositeRows(params, fixture, ox, oy), (std::vector<std::string>{"....", "..AB", "..CD", "...."}));
}

TEST(TilemapComposite, DualGridDrawsHalfACellDownLeft) {
    TilemapCompositeFixture fixture({"AB", "CD"}, 2, 2, 1);
    TileCells cells;
    cells.setTile(CellCoord{0, 0}, 0);
    CompositeParams params = baseParams(cells, fixture, TileGridLayout::Rectangle, 2, 2);
    params.dualGrid = true;
    params.region = CellRect::of(CellCoord{0, 0}, CellCoord{0, 0});
    int ox, oy;
    EXPECT_EQ(compositeRows(params, fixture, ox, oy), (std::vector<std::string>{"AB", "CD"}));
    EXPECT_EQ(ox, -1);
    EXPECT_EQ(oy, 1);
}

TEST(TilemapComposite, ScaleRepeatsPixels) {
    TilemapCompositeFixture fixture({"AB", "CD"}, 2, 2, 1);
    TileCells cells;
    cells.setTile(CellCoord{0, 0}, 0);
    CompositeParams params = baseParams(cells, fixture, TileGridLayout::Rectangle, 2, 2);
    params.scale = 2;
    params.region = CellRect::of(CellCoord{0, 0}, CellCoord{0, 0});
    int ox, oy;
    EXPECT_EQ(compositeRows(params, fixture, ox, oy), (std::vector<std::string>{"AABB", "AABB", "CCDD", "CCDD"}));
}

TEST(TilemapComposite, SameArgumentsGiveTheSameBytes) {
    TilemapCompositeFixture fixture({"AB", "CD"}, 2, 2, 1);
    TileCells cells;
    for (int y = 0; y < 4; y++) {
        for (int x = 0; x < 4; x++) cells.setTile(CellCoord{x, y}, 0, x % 2 ? TILE_FLIP_X : TILE_FLIP_Y);
    }
    CompositeParams params = baseParams(cells, fixture, TileGridLayout::Hexagon, 4, 4);
    params.region = CellRect::of(CellCoord{0, 0}, CellCoord{3, 3});
    CompositeResult a, b;
    PixelProblem error;
    ASSERT_TRUE(compositeLayer(params, fixture.pixels, a, error));
    ASSERT_TRUE(compositeLayer(params, fixture.pixels, b, error));
    EXPECT_EQ(a.image.hash(), b.image.hash());
    EXPECT_FALSE(a.image.empty());
}

TEST(TilemapComposite, MissingTilesAreCounted) {
    TilemapCompositeFixture fixture({"AB", "CD"}, 2, 2, 1);
    TileCells cells;
    cells.setTile(CellCoord{0, 0}, 9);
    CompositeParams params = baseParams(cells, fixture, TileGridLayout::Rectangle, 2, 2);
    params.region = CellRect::of(CellCoord{0, 0}, CellCoord{0, 0});
    CompositeResult out;
    PixelProblem error;
    ASSERT_TRUE(compositeLayer(params, fixture.pixels, out, error));
    EXPECT_EQ(out.missing, 1u);
    EXPECT_EQ(rowsOf(out.image), (std::vector<std::string>{"..", ".."}));
}

TEST(TilemapComposite, ScaleOutsideTheRangeIsTyped) {
    TilemapCompositeFixture fixture({"AB", "CD"}, 2, 2, 1);
    TileCells cells;
    CompositeParams params = baseParams(cells, fixture, TileGridLayout::Rectangle, 2, 2);
    params.scale = 9;
    params.region = CellRect::of(CellCoord{0, 0}, CellCoord{0, 0});
    CompositeResult out;
    PixelProblem error;
    EXPECT_FALSE(compositeLayer(params, fixture.pixels, out, error));
    EXPECT_EQ(error.field, "scale");
}

// R76: the image is capped by its area, not only per side: 900 x 900 cells of 5-pixel tiles are
// 4,500 pixels a side (under the 65,535 per side) but 20 megapixels; the error names the fix
TEST(TilemapComposite, ImagePastThePixelLimitIsTyped) {
    TilemapCompositeFixture fixture({"AAAAA", "AAAAA", "AAAAA", "AAAAA", "AAAAA"}, 5, 5, 1);
    TileCells cells;
    cells.setTile(CellCoord{0, 0}, 0);
    CompositeParams params = baseParams(cells, fixture, TileGridLayout::Rectangle, 5, 5);
    params.region = CellRect::of(CellCoord{0, 0}, CellCoord{899, 899});
    CompositeResult out;
    PixelProblem error;
    EXPECT_FALSE(compositeLayer(params, fixture.pixels, out, error));
    EXPECT_EQ(error.kind, "region_too_large");
    EXPECT_NE(error.fix.find("region"), std::string::npos) << error.fix;
    EXPECT_NE(error.fix.find("scale"), std::string::npos) << error.fix;
    EXPECT_TRUE(out.image.empty());

    // 819 x 819 cells (4,095 pixels a side) are under the limit and draw
    params.region = CellRect::of(CellCoord{0, 0}, CellCoord{818, 818});
    EXPECT_TRUE(compositeLayer(params, fixture.pixels, out, error)) << error.message;
}

// S106 R121, R36, R37, R26: a layer's generated or baked entries are drawn as the chunk builder
// draws them: after the cell's tile, a higher order first (the first rule on top), each moved by its
// pixel offset with its alpha; a Rule layer's painted cell hides the entries anchored there
TEST(TilemapComposite, EntriesDrawInReverseRuleOrderWithOffsetsAndAlpha) {
    TilemapCompositeFixture fixture({"AB"}, 1, 1, 2);
    TileCells cells;
    TileEntries entries;
    TileEntry top, below, lifted;
    top.value = makeCellValue(1, 0);                 // B, order 0: on top
    top.order = 0;
    below.value = makeCellValue(0, 0);               // A, order 1: under it
    below.order = 1;
    const TileEntry stack[] = {top, below};
    entries.replaceAt(CellCoord{0, 0}, stack);
    lifted.value = makeCellValue(0, 0);              // A, one pixel up, half opaque
    lifted.offsetY = 1;
    lifted.alpha = 128;
    const TileEntry one[] = {lifted};
    entries.replaceAt(CellCoord{1, 0}, one);

    CompositeParams params = baseParams(cells, fixture, TileGridLayout::Rectangle, 1, 1);
    params.region = CellRect::of(CellCoord{0, 0}, CellCoord{1, 0});
    params.entries = &entries;
    CompositeResult out;
    PixelProblem error;
    ASSERT_TRUE(compositeLayer(params, fixture.pixels, out, error)) << error.message;
    EXPECT_EQ(rowsOf(out.image), (std::vector<std::string>{".A", "B."})) << "B (order 0) over A; the lifted A one pixel up";
    EXPECT_NEAR((int)out.image.at(1, 0)[3], 128, 1) << "the entry's alpha";
    EXPECT_EQ(out.image.at(0, 1)[3], 255);

    // a painted cell: under its entries on a baked layer, hiding them on a Rule layer
    cells.setTile(CellCoord{0, 0}, 0);
    ASSERT_TRUE(compositeLayer(params, fixture.pixels, out, error));
    EXPECT_EQ(rowsOf(out.image)[1], "B.") << "baked entries draw over the cell's tile";
    params.cellsHideEntries = true;
    ASSERT_TRUE(compositeLayer(params, fixture.pixels, out, error));
    EXPECT_EQ(rowsOf(out.image)[1], "A.") << "a Rule layer's painted tile hides its generated ones";
}

}  // namespace TilemapCompositeTest_cpp
