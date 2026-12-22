// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

// AC3, AC4, AC10 and the solver budgets of AC29 (docs/specs/S106-level-design.md R16-R19, R22-R28,
// R34, R86, R87, D4, D5, §6.5). Goldens are entry lists written by hand from the spec's rules for
// small fixture grids, except the random ones: the hash, noise and pick values were computed by an
// independent Python implementation of the documented mix (MurmurHash3's block step and finaliser,
// the 16.16 value noise of TileRuleNoise.h), not by this code, so they pin both the formulas and
// every platform's arithmetic (the web and Android gates run this suite too).
//
// An entry is written "x,y tile[x][y][t][@ox,oy][ aN]/order": its anchor cell, its tile id, its
// flip X, flip Y and transpose bits, its pixel offset when not zero, its alpha when not 255, and
// its order.

#include "tilemap/TileCells.h"
#include "tilemap/TileEntries.h"
#include "tilemap/TileRuleNoise.h"
#include "tilemap/TileRuleSolver.h"
#include "tilemap/TileRules.h"
#include "tilemap/Tileset.h"
#include "../support/AllocationCounter.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <map>
#include <random>
#include <set>
#include <string>
#include <vector>

namespace TileRuleSolverTest_cpp {

using namespace jasperengine;

namespace {

    using SolverClock = std::chrono::steady_clock;

    // values: Solid 1 and Grass 3 in group Ground, Water 2
    std::string solverDoc(const std::string& groups, const std::string& layerOutside = "extend"){
        return R"({"version": 1, "next_id": 1000, "values": [{"value": 1, "name": "Solid", "group": "Ground"}, {"value": 2, "name": "Water"},
                   {"value": 3, "name": "Grass", "group": "Ground"}], "layers": [{"name": "Walls", "outside": ")" + layerOutside + R"(", "groups": [)" + groups + "]}]}";
    }

    // one group "G" holding `rules`
    std::string solverGroup(const std::string& rules, const std::string& extra = std::string()){
        return R"({"name": "G")" + extra + R"(, "rules": [)" + rules + "]}";
    }

    TileRulesData solverRules(const std::string& text){
        TileRulesData data;
        std::vector<TilesetProblem> problems;
        EXPECT_TRUE(tilerules::parse(text, data, problems)) << (problems.empty() ? std::string() : problems.back().message);
        return data;
    }

    // ids 0-99, 16 x 16
    TilesetData solverTileset(int count = 100){
        TilesetData data;
        data.tileWidth = 16;
        data.tileHeight = 16;
        for (int i = 0; i < count; i++)
            data.addTile(0, i, 0);
        return data;
    }

    // rows top first; '#' Solid, '~' Water, 'g' Grass, '.' empty; the last row is y = originY
    TileCells solverValues(const std::vector<std::string>& rows, int originX = 0, int originY = 0, int chunkSize = 32){
        TileCells cells(chunkSize);
        for (size_t r = 0; r < rows.size(); r++){
            const int y = originY + (int)(rows.size() - 1 - r);
            for (size_t c = 0; c < rows[r].size(); c++){
                const char ch = rows[r][c];
                const uint8_t value = ch == '#' ? 1 : ch == '~' ? 2 : ch == 'g' ? 3 : 0;
                if (value)
                    cells.setTerrainValue(CellCoord{originX + (int)c, y}, value);
            }
        }
        return cells;
    }

    std::string solverEntryText(const TileCellEntry& item){
        const TileEntry& e = item.entry;
        std::string text = std::to_string(item.cell.x) + "," + std::to_string(item.cell.y) + " " + std::to_string(cellValueTile(e.value));
        if (e.value & TILE_FLIP_X) text += "x";
        if (e.value & TILE_FLIP_Y) text += "y";
        if (e.value & TILE_TRANSPOSE) text += "t";
        if (e.offsetX != 0 || e.offsetY != 0)
            text += "@" + std::to_string(e.offsetX) + "," + std::to_string(e.offsetY);
        if (e.alpha != 255)
            text += " a" + std::to_string(e.alpha);
        return text + "/" + std::to_string(e.order);
    }

    struct SolverRun{
        std::vector<std::string> entries;
        tilerules::SolveStats stats;
    };

    // solves the whole region (solveRegion, or `rect`) and lists the entries in the solver's order
    SolverRun solverRun(const TileRulesData& rules, const TileCells& values, const TilesetData& tileset, std::vector<std::string> enabledGroups = {},
                        std::span<const uint8_t> opaque = {}, const CellRect* bounds = nullptr, uint32_t seed = 7, const CellRect* rect = nullptr){
        SolverRun run;
        tilerules::SolveContext ctx{rules, 0, tileset};
        ctx.seed = seed;
        ctx.enabledGroups = enabledGroups;
        ctx.opaque = opaque;
        ctx.stats = &run.stats;
        if (bounds){
            ctx.bounded = true;
            ctx.bounds = *bounds;
        }
        std::vector<TileCellEntry> out;
        EXPECT_TRUE(tilerules::solveEntries(values, ctx, rect ? *rect : tilerules::solveRegion(values, ctx), out));
        for (const TileCellEntry& item : out)
            run.entries.push_back(solverEntryText(item));
        return run;
    }

    using Lines = std::vector<std::string>;

    // the 47 blob pieces as 3 x 3 rules (a corner counts only between two sides that hold the
    // value), most constrained first, then the fill: R86's rule layer
    std::string solverBlob47Rules(){
        // n ne e se s sw w nw as bits 0-7
        std::set<int> masks;
        for (int m = 0; m < 256; m++){
            int c = m;
            const auto side = [&](int bit){ return (m >> bit) & 1; };
            if (!(side(0) && side(2))) c &= ~(1 << 1);
            if (!(side(2) && side(4))) c &= ~(1 << 3);
            if (!(side(4) && side(6))) c &= ~(1 << 5);
            if (!(side(6) && side(0))) c &= ~(1 << 7);
            masks.insert(c);
        }
        EXPECT_EQ(masks.size(), 47u);
        struct Piece{ int constrained; int mask; std::string text; };
        std::vector<Piece> pieces;
        for (int m : masks){
            const auto token = [&](int bit, bool corner){
                if (corner){
                    const int a = (bit + 7) % 8, b = (bit + 1) % 8;
                    if (!((m >> a) & 1) || !((m >> b) & 1))
                        return std::string(".");
                }
                return ((m >> bit) & 1) ? std::string("Solid") : std::string("!Solid");
            };
            const std::string rows = "[\"" + token(7, true) + " " + token(0, false) + " " + token(1, true) + "\", \"" + token(6, false) + " Solid " + token(2, false) + "\", \"" +
                                     token(5, true) + " " + token(4, false) + " " + token(3, true) + "\"]";
            int constrained = 1;
            for (int bit = 0; bit < 8; bit++)
                constrained += token(bit, bit % 2 == 1) != ".";
            pieces.push_back(Piece{constrained, m, rows});
        }
        std::stable_sort(pieces.begin(), pieces.end(), [](const Piece& a, const Piece& b){ return a.constrained > b.constrained; });
        std::string rules;
        for (size_t i = 0; i < pieces.size(); i++)
            rules += R"({"id": )" + std::to_string(i) + R"(, "salt": )" + std::to_string(1000 + i) + R"(, "pattern": )" + pieces[i].text + R"(, "tiles": [)" + std::to_string(i) + "]},";
        rules += R"({"id": 47, "salt": 2000, "pattern": ["Solid"], "tiles": [47, 48]})";
        return rules;
    }

    double solverMicros(SolverClock::time_point start, int repeats){
        return std::chrono::duration<double, std::micro>(SolverClock::now() - start).count() / repeats;
    }

}

// ---- AC3: order, stop, variants, filters, stamps, outside, groups, tiles

// R16: rules run in list order, a stop rule ends the cell, the first rule's order is 0
TEST(TileRuleSolver, RulesRunInOrderAndStopEndsTheCell){
    const TileRulesData rules = solverRules(solverDoc(solverGroup(R"(
        {"id": 1, "salt": 1, "pattern": [". _ .", ". Solid .", ". . ."], "tiles": [10]},
        {"id": 2, "salt": 2, "pattern": ["Solid"], "tiles": [11], "stop": false},
        {"id": 3, "salt": 3, "pattern": ["Solid"], "tiles": [12]},
        {"id": 4, "salt": 4, "pattern": ["Solid"], "tiles": [13]})")));
    const TileCells values = solverValues({".#.", "###"});
    EXPECT_EQ(solverRun(rules, values, solverTileset()).entries, (Lines{"0,0 10/0", "1,0 11/1", "1,0 12/2", "2,0 10/0", "1,1 10/0"}));
}

// R17: mirrors, with stop the first matching variant only, without it every one; tiles carry
// the variant's flip bits
TEST(TileRuleSolver, MirrorsAddVariantsWithTheirFlips){
    const TileCells values = solverValues({"~#~"}, -1, 0);
    const std::string pattern = R"("pattern": [". . .", ". Solid Water", ". . ."], "tiles": [20], "mirror": "x")";
    EXPECT_EQ(solverRun(solverRules(solverDoc(solverGroup(R"({"id": 1, "salt": 1, )" + pattern + "}"))), values, solverTileset()).entries, (Lines{"0,0 20/0"}));
    EXPECT_EQ(solverRun(solverRules(solverDoc(solverGroup(R"({"id": 1, "salt": 1, "stop": false, )" + pattern + "}"))), values, solverTileset()).entries,
              (Lines{"0,0 20/0", "0,0 20x/0"}));
    // the mirror alone matches where the base does not
    const TileCells west = solverValues({"~#."}, -1, 0);
    EXPECT_EQ(solverRun(solverRules(solverDoc(solverGroup(R"({"id": 1, "salt": 1, )" + pattern + "}"))), west, solverTileset()).entries, (Lines{"0,0 20x/0"}));
    const std::string mirrorY = R"({"id": 1, "salt": 1, "pattern": [". Water .", ". Solid .", ". . ."], "tiles": [21], "mirror": "y"})";
    EXPECT_EQ(solverRun(solverRules(solverDoc(solverGroup(mirrorY))), solverValues({"#", "~"}), solverTileset()).entries, (Lines{"0,1 21y/0"}));
}

// R17: rotate adds the quarter turns: east turns to south (flip X and transpose), west (both
// flips), north (flip Y and transpose)
TEST(TileRuleSolver, RotateAddsTheTurnsWithTheirTransforms){
    const TileRulesData rules = solverRules(solverDoc(solverGroup(R"({"id": 1, "salt": 1, "pattern": [". . .", ". Solid Water", ". . ."], "tiles": [20], "rotate": true})")));
    const TilesetData tileset = solverTileset();
    EXPECT_EQ(solverRun(rules, solverValues({"#~"}), tileset).entries, (Lines{"0,0 20/0"}));
    EXPECT_EQ(solverRun(rules, solverValues({"#", "~"}, 0, -1), tileset).entries, (Lines{"0,0 20xt/0"}));
    EXPECT_EQ(solverRun(rules, solverValues({"~#"}, -1, 0), tileset).entries, (Lines{"0,0 20xy/0"}));
    EXPECT_EQ(solverRun(rules, solverValues({"~", "#"}), tileset).entries, (Lines{"0,0 20yt/0"}));
}

// R17: identical variants are tried once, and pixel offsets turn with the variant
TEST(TileRuleSolver, IdenticalVariantsOnceAndOffsetsTurn){
    const TileRulesData symmetric = solverRules(solverDoc(solverGroup(R"({"id": 1, "salt": 1, "pattern": ["Solid"], "tiles": [21], "rotate": true, "mirror": "xy", "stop": false})")));
    EXPECT_EQ(solverRun(symmetric, solverValues({"#"}), solverTileset()).entries, (Lines{"0,0 21/0"}));
    const TileRulesData offset = solverRules(solverDoc(solverGroup(R"({"id": 1, "salt": 1, "pattern": [". . .", ". Solid Water", ". . ."], "tiles": [20], "rotate": true, "offset": [3, 1]})")));
    EXPECT_EQ(solverRun(offset, solverValues({"#~"}), solverTileset()).entries, (Lines{"0,0 20@3,1/0"}));
    EXPECT_EQ(solverRun(offset, solverValues({"#", "~"}, 0, -1), solverTileset()).entries, (Lines{"0,0 20xt@1,-3/0"}));
}

// R18: every by floored modulo, negative coordinates included
TEST(TileRuleSolver, EveryUsesFlooredModulo){
    const TileRulesData rules = solverRules(solverDoc(solverGroup(R"({"id": 1, "salt": 1, "pattern": ["Solid"], "tiles": [5], "every": {"x": 3, "y": 1, "offset_x": 1}})")));
    EXPECT_EQ(solverRun(rules, solverValues({"############"}, -6, 0), solverTileset()).entries, (Lines{"-5,0 5/0", "-2,0 5/0", "1,0 5/0", "4,0 5/0"}));
}

// R18: checker shifts the test by one on alternate rows (or columns)
TEST(TileRuleSolver, CheckerShiftsAlternateRowsOrColumns){
    const TileCells values = solverValues({"####", "####", "####", "####"}, 0, -1);
    const TileRulesData rows = solverRules(solverDoc(solverGroup(R"({"id": 1, "salt": 1, "pattern": ["Solid"], "tiles": [5], "every": {"x": 2, "y": 1}, "checker": "rows"})")));
    EXPECT_EQ(solverRun(rows, values, solverTileset()).entries,
              (Lines{"1,-1 5/0", "3,-1 5/0", "0,0 5/0", "2,0 5/0", "1,1 5/0", "3,1 5/0", "0,2 5/0", "2,2 5/0"}));
    const TileRulesData columns = solverRules(solverDoc(solverGroup(R"({"id": 1, "salt": 1, "pattern": ["Solid"], "tiles": [5], "every": {"x": 1, "y": 2}, "checker": "columns"})")));
    EXPECT_EQ(solverRun(columns, values, solverTileset()).entries,
              (Lines{"1,-1 5/0", "3,-1 5/0", "0,0 5/0", "2,0 5/0", "1,1 5/0", "3,1 5/0", "0,2 5/0", "2,2 5/0"}));
}

// R20, R17: a stamp draws its rectangle with its anchor on the matched cell; a turned stamp turns
// its cells and each tile
TEST(TileRuleSolver, StampsFollowTheirAnchorAndTurn){
    const TilesetData tileset = solverTileset();
    const TileCells one = solverValues({"#"});
    const TileRulesData bottomLeft = solverRules(solverDoc(solverGroup(R"({"id": 1, "salt": 1, "pattern": ["Solid"], "stamps": [{"tiles": [[10, 11], [22, 23]], "anchor": [0, 0]}]})")));
    EXPECT_EQ(solverRun(bottomLeft, one, tileset).entries, (Lines{"0,0 22/0", "0,0 23@16,0/0", "0,0 10@0,16/0", "0,0 11@16,16/0"}));
    const TileRulesData topRight = solverRules(solverDoc(solverGroup(R"({"id": 1, "salt": 1, "pattern": ["Solid"], "stamps": [{"tiles": [[10, 11], [22, null]], "anchor": [1, 1]}]})")));
    EXPECT_EQ(solverRun(topRight, one, tileset).entries, (Lines{"0,0 22@-16,-16/0", "0,0 10@-16,0/0", "0,0 11/0"}));
    const TileRulesData turned = solverRules(solverDoc(solverGroup(
        R"({"id": 1, "salt": 1, "pattern": [". . .", ". Solid Water", ". . ."], "rotate": true, "stamps": [{"tiles": [[10, 11], [22, 23]], "anchor": [0, 0]}]})")));
    EXPECT_EQ(solverRun(turned, solverValues({"#", "~"}, 0, -1), tileset).entries, (Lines{"0,0 22xt/0", "0,0 23xt@0,-16/0", "0,0 10xt@16,0/0", "0,0 11xt@16,-16/0"}));
}

// R4, R15: outside a bounded layer's cells a pattern reads extend, empty, a value or fails;
// stored values outside are never read and cells outside are never solved
TEST(TileRuleSolver, OutsideTheBoundsReadsByItsMode){
    const TilesetData tileset = solverTileset();
    const TileCells values = solverValues({"###~#"});
    const CellRect bounds = CellRect::of(CellCoord{0, 0}, CellCoord{2, 0});
    const std::string eastSolid = R"("pattern": [". . .", ". Solid Solid", ". . ."], "tiles": [30])";
    const auto run = [&](const std::string& rule, const std::string& layerOutside){
        return solverRun(solverRules(solverDoc(solverGroup(rule), layerOutside)), values, tileset, {}, {}, &bounds).entries;
    };
    EXPECT_EQ(run(R"({"id": 1, "salt": 1, )" + eastSolid + "}", "extend"), (Lines{"0,0 30/0", "1,0 30/0", "2,0 30/0"}));
    EXPECT_EQ(run(R"({"id": 1, "salt": 1, )" + eastSolid + "}", "empty"), (Lines{"0,0 30/0", "1,0 30/0"}));
    EXPECT_EQ(run(R"({"id": 1, "salt": 1, "pattern": [". . .", ". Solid _", ". . ."], "tiles": [30]})", "empty"), (Lines{"2,0 30/0"}));
    EXPECT_EQ(run(R"({"id": 1, "salt": 1, "pattern": [". . .", ". Solid Water", ". . ."], "tiles": [30]})", "Water"), (Lines{"2,0 30/0"}));
    EXPECT_EQ(run(R"({"id": 1, "salt": 1, "pattern": [". . .", ". Solid !Water", ". . ."], "tiles": [30]})", "fail"), (Lines{"0,0 30/0", "1,0 30/0"}));
    // a rule's own outside wins over its layer's
    EXPECT_EQ(run(R"({"id": 1, "salt": 1, "outside": "extend", )" + eastSolid + "}", "fail"), (Lines{"0,0 30/0", "1,0 30/0", "2,0 30/0"}));
    // unbounded, the stored Water at (3, 0) is read and the Solid at (4, 0) solved
    EXPECT_EQ(solverRun(solverRules(solverDoc(solverGroup(R"({"id": 1, "salt": 1, "pattern": [". . .", ". Solid Water", ". . ."], "tiles": [30]})"))), values, tileset).entries,
              (Lines{"2,0 30/0"}));
}

// R24: optional groups apply only on the layers that list them; disabled groups never
TEST(TileRuleSolver, OptionalGroupsApplyPerLayer){
    const TileRulesData rules = solverRules(solverDoc(R"({"name": "Plants", "optional": true, "rules": [{"id": 1, "salt": 1, "pattern": ["Solid"], "tiles": [40], "stop": false}]},
        {"name": "Base", "rules": [{"id": 2, "salt": 2, "pattern": ["Solid"], "tiles": [41]}]},
        {"name": "Off", "enabled": false, "rules": [{"id": 3, "salt": 3, "pattern": ["Solid"], "tiles": [42]}]})"));
    const TileCells values = solverValues({"#"});
    EXPECT_EQ(solverRun(rules, values, solverTileset()).entries, (Lines{"0,0 41/0"}));
    EXPECT_EQ(solverRun(rules, values, solverTileset(), {"Plants"}).entries, (Lines{"0,0 40/0", "0,0 41/1"}));
}

// R14: groups, any, empty and negations read the value table
TEST(TileRuleSolver, GroupAnyAndEmptyTokensMatch){
    const TileRulesData rules = solverRules(solverDoc(solverGroup(R"(
        {"id": 1, "salt": 1, "pattern": [". _ .", ". #Ground .", ". . ."], "tiles": [1]},
        {"id": 2, "salt": 2, "pattern": ["!#Ground"], "tiles": [2]},
        {"id": 3, "salt": 3, "pattern": ["*"], "tiles": [3]})")));
    // "!#Ground" passes an empty cell, so the grid's own cells only
    const CellRect grid = CellRect::of(CellCoord{0, 0}, CellCoord{2, 1});
    EXPECT_EQ(solverRun(rules, solverValues({"g~#", "#~#"}), solverTileset(), {}, {}, nullptr, 7, &grid).entries,
              (Lines{"0,0 3/2", "1,0 2/1", "2,0 3/2", "0,1 1/0", "1,1 2/1", "2,1 1/0"}));
}

// R25: an id the layer's tileset lacks draws nothing and is reported; a stop rule still ends the cell
TEST(TileRuleSolver, AMissingTileDrawsNothingAndIsReported){
    const TileRulesData rules = solverRules(solverDoc(solverGroup(R"({"id": 1, "salt": 1, "pattern": ["Solid"], "tiles": [77]}, {"id": 2, "salt": 2, "pattern": ["Solid"], "tiles": [5]})")));
    const TilesetData tileset = solverTileset(60);
    const TileCells values = solverValues({"##"});
    const SolverRun run = solverRun(rules, values, tileset);
    EXPECT_TRUE(run.entries.empty());
    EXPECT_EQ(run.stats.missingTiles, 2u);
    tilerules::SolveContext ctx{rules, 0, tileset};
    EXPECT_EQ(tilerules::missingTiles(ctx), (std::vector<int32_t>{77}));
    const tilerules::Coverage coverage = tilerules::coverage(values, ctx, tilerules::solveRegion(values, ctx));
    EXPECT_EQ(coverage.missingTiles, (std::vector<int32_t>{77}));
    // the same ids with a tileset that has them (R25: a re-skin by a tileset with the same ids)
    EXPECT_EQ(solverRun(rules, values, solverTileset()).entries, (Lines{"0,0 77/0", "1,0 77/0"}));
}

// R22, D4: a tile hidden under an opaque cell-sized tile is not made, and that is counted
TEST(TileRuleSolver, TilesUnderAnOpaqueTileAreNotMade){
    const TileCells values = solverValues({"###"});
    std::vector<uint8_t> opaque(100, 0);
    opaque[1] = 1;
    const TileRulesData rules = solverRules(solverDoc(solverGroup(R"({"id": 1, "salt": 1, "pattern": ["Solid"], "tiles": [1], "stop": false}, {"id": 2, "salt": 2, "pattern": ["Solid"], "tiles": [2]})")));
    const SolverRun dropped = solverRun(rules, values, solverTileset(), {}, opaque);
    EXPECT_EQ(dropped.entries, (Lines{"0,0 1/0", "1,0 1/0", "2,0 1/0"}));
    EXPECT_EQ(dropped.stats.opaqueStops, 3u);
    // without opacity, or when the tile is translucent or moved, both are made
    EXPECT_EQ(solverRun(rules, values, solverTileset()).entries.size(), 6u);
    const TileRulesData translucent = solverRules(solverDoc(solverGroup(R"({"id": 1, "salt": 1, "pattern": ["Solid"], "tiles": [1], "stop": false, "alpha": 0.5}, {"id": 2, "salt": 2, "pattern": ["Solid"], "tiles": [2]})")));
    const SolverRun kept = solverRun(translucent, values, solverTileset(), {}, opaque);
    EXPECT_EQ(kept.entries.size(), 6u);
    EXPECT_EQ(kept.entries[0], "0,0 1 a128/0");
    EXPECT_EQ(kept.stats.opaqueStops, 0u);
    const TileRulesData moved = solverRules(solverDoc(solverGroup(R"({"id": 1, "salt": 1, "pattern": ["Solid"], "tiles": [1], "stop": false, "offset": [0, 2]}, {"id": 2, "salt": 2, "pattern": ["Solid"], "tiles": [2]})")));
    EXPECT_EQ(solverRun(moved, values, solverTileset(), {}, opaque).entries.size(), 6u);
}

// R17: rules need a Rectangle or Isometric Grid
TEST(TileRuleSolver, StaggeredAndHexagonLayoutsAreRefused){
    EXPECT_TRUE(tilerules::supportsLayout(TileGridLayout::Rectangle));
    EXPECT_TRUE(tilerules::supportsLayout(TileGridLayout::Isometric));
    EXPECT_FALSE(tilerules::supportsLayout(TileGridLayout::IsometricStaggered));
    EXPECT_FALSE(tilerules::supportsLayout(TileGridLayout::Hexagon));
    const TileRulesData rules = solverRules(solverDoc(solverGroup(R"({"id": 1, "salt": 1, "pattern": ["Solid"], "tiles": [1]})")));
    const TilesetData tileset = solverTileset();
    tilerules::SolveContext ctx{rules, 0, tileset};
    ctx.layout = TileGridLayout::Hexagon;
    TileEntries out;
    const TileEntry kept[1] = {TileEntry{makeCellValue(3, 0), 0, 0, 0, 0, 255}};
    out.replaceAt(CellCoord{0, 0}, kept);
    EXPECT_FALSE(tilerules::solve(solverValues({"#"}), ctx, CellRect::of(CellCoord{0, 0}, CellCoord{0, 0}), out));
    EXPECT_EQ(cellValueTile(out.at(CellCoord{0, 0})[0].value), 3) << "out untouched";
    ctx.layout = TileGridLayout::Rectangle;
    ctx.ruleLayer = 4;
    EXPECT_FALSE(tilerules::solve(solverValues({"#"}), ctx, CellRect::of(CellCoord{0, 0}, CellCoord{0, 0}), out));
}

// R23: over 1,000 random edits, affected() holds every cell whose entries changed (brute force)
// and is exactly the edit grown by floor(N / 2), N the largest pattern side
TEST(TileRuleSolver, AffectedHoldsEveryChangedCellAndNeverMore){
    const TileRulesData rules = solverRules(solverDoc(solverGroup(R"(
        {"id": 1, "salt": 1, "pattern": [". . _ . .", ". . . . .", ". . Solid . .", ". . . . .", ". . . . ."], "tiles": [1, 2], "stop": false, "chance": 0.7},
        {"id": 2, "salt": 2, "pattern": [". _ .", "!Solid Solid .", ". . ."], "tiles": [3], "mirror": "x"},
        {"id": 3, "salt": 3, "pattern": ["#Ground"], "tiles": [4, 5], "jitter": {"x": [-1, 1], "y": [0, 0]}},
        {"id": 4, "salt": 4, "pattern": ["_"], "stamps": [{"tiles": [[6, 7]], "anchor": [0, 0]}], "every": {"x": 3, "y": 2}, "noise": {"scale": 4, "octaves": 2, "seed": 3, "coverage": 0.5}})")));
    const TilesetData tileset = solverTileset();
    const auto compiled = tilerules::compile(rules, 0, {});
    ASSERT_EQ(tilerules::compiledMaxSide(*compiled), 5);
    std::mt19937 random(2024);
    TileCells values(8);
    for (int y = 0; y < 24; y++){
        for (int x = 0; x < 24; x++)
            values.setTerrainValue(CellCoord{x, y}, (uint8_t)(random() % 4));
    }
    const CellRect world = CellRect::of(CellCoord{-3, -3}, CellCoord{26, 26});
    const CellRect bounds = CellRect::of(CellCoord{2, 1}, CellCoord{20, 22});
    const auto solveAll = [&](bool bounded){
        tilerules::SolveContext ctx{rules, 0, tileset};
        ctx.compiled = compiled.get();
        ctx.bounded = bounded;
        ctx.bounds = bounds;
        TileEntries out(8);
        EXPECT_TRUE(tilerules::solve(values, ctx, world, out));
        return out;
    };
    int changedTotal = 0;
    for (int edit = 0; edit < 1000; edit++){
        const bool bounded = edit % 2 == 1;
        const TileEntries before = solveAll(bounded);
        const CellCoord a{(int32_t)(random() % 24), (int32_t)(random() % 24)};
        const CellCoord b{a.x + (int32_t)(random() % 3), a.y + (int32_t)(random() % 2)};
        const CellRect changed = CellRect::of(a, b);
        for (int64_t y = changed.minY; y <= changed.maxY; y++){
            for (int64_t x = changed.minX; x <= changed.maxX; x++)
                values.setTerrainValue(CellCoord{(int32_t)x, (int32_t)y}, (uint8_t)(random() % 4));
        }
        const TileEntries after = solveAll(bounded);
        const CellRect box = tilerules::affected(rules, 0, changed);
        ASSERT_EQ(box, CellRect::of(CellCoord{changed.minX - 2, changed.minY - 2}, CellCoord{changed.maxX + 2, changed.maxY + 2}));
        for (int64_t y = world.minY; y <= world.maxY; y++){
            for (int64_t x = world.minX; x <= world.maxX; x++){
                const CellCoord cell{(int32_t)x, (int32_t)y};
                const std::span<const TileEntry> was = before.at(cell), now = after.at(cell);
                if (std::equal(was.begin(), was.end(), now.begin(), now.end()))
                    continue;
                changedTotal++;
                ASSERT_TRUE(box.contains(cell)) << "edit " << edit << ": (" << x << ", " << y << ") changed outside the affected box";
            }
        }
    }
    EXPECT_GT(changedTotal, 1000) << "the edits changed entries";
    // with the optional groups of a layer: only those enabled count
    const TileRulesData optional = solverRules(solverDoc(R"({"name": "Big", "optional": true, "rules": [{"id": 1, "salt": 1, "pattern": [". . . . . . .", ". . . . . . .", ". . . . . . .", ". . . Solid . . .", ". . . . . . .", ". . . . . . .", ". . . . . . _"], "tiles": [1]}]},
        {"name": "Small", "rules": [{"id": 2, "salt": 2, "pattern": [". _ .", ". Solid .", ". . ."], "tiles": [1]}]})"));
    const CellRect cell = CellRect::of(CellCoord{0, 0}, CellCoord{0, 0});
    EXPECT_EQ(tilerules::affected(optional, 0, cell, std::vector<std::string>{}), CellRect::of(CellCoord{-1, -1}, CellCoord{1, 1}));
    EXPECT_EQ(tilerules::affected(optional, 0, cell, std::vector<std::string>{"Big"}), CellRect::of(CellCoord{-3, -3}, CellCoord{3, 3}));
    EXPECT_EQ(tilerules::affected(optional, 0, cell), CellRect::of(CellCoord{-3, -3}, CellCoord{3, 3}));
}

// R34, R85: a full solve equals the union of chunk solves done in any order, and unchanged chunks
// keep their revision
TEST(TileRuleSolver, AFullSolveEqualsChunkSolvesInAnyOrder){
    const TileRulesData rules = solverRules(solverDoc(solverGroup(solverBlob47Rules())));
    const TilesetData tileset = solverTileset();
    TileCells values(8);
    for (int y = -20; y < 30; y++){
        for (int x = -15; x < 40; x++){
            if (tilerules::valueNoise(5, 6, 2, x, y) < 30000)
                values.setTerrainValue(CellCoord{x, y}, 1);
        }
    }
    tilerules::SolveContext ctx{rules, 0, tileset};
    const auto compiled = tilerules::compile(rules, 0, {});
    ctx.compiled = compiled.get();
    const CellRect region = tilerules::solveRegion(values, ctx);
    TileEntries full(8);
    ASSERT_TRUE(tilerules::solve(values, ctx, region, full));
    ASSERT_GT(full.entryCount(), 500u);

    std::vector<CellRect> chunks;
    for (int64_t cy = region.minY >> 3; cy <= region.maxY >> 3; cy++){
        for (int64_t cx = region.minX >> 3; cx <= region.maxX >> 3; cx++)
            chunks.push_back(CellRect::of(CellCoord{(int32_t)cx * 8, (int32_t)cy * 8}, CellCoord{(int32_t)cx * 8 + 7, (int32_t)cy * 8 + 7}));
    }
    std::mt19937 random(9);
    for (int round = 0; round < 3; round++){
        std::shuffle(chunks.begin(), chunks.end(), random);
        TileEntries pieces(8);
        for (const CellRect& chunk : chunks)
            ASSERT_TRUE(tilerules::solve(values, ctx, chunk, pieces));
        EXPECT_TRUE(pieces == full) << "round " << round;
    }
    // solving again changes no chunk
    std::vector<ChunkCoord> changed;
    ASSERT_TRUE(tilerules::solve(values, ctx, region, full, &changed));
    EXPECT_TRUE(changed.empty());
    // one value changed: only the chunks around it
    values.setTerrainValue(CellCoord{3, 3}, values.getTerrainValue(CellCoord{3, 3}) ? 0 : 1);
    ASSERT_TRUE(tilerules::solve(values, ctx, tilerules::affected(rules, 0, CellRect::of(CellCoord{3, 3}, CellCoord{3, 3})), full, &changed));
    EXPECT_FALSE(changed.empty());
    EXPECT_LE(changed.size(), 1u) << "the 3 x 3 box around (3, 3) lies in chunk (0, 0)";
}

// ---- AC4: randomness and noise are a fixed function of their inputs on every platform

TEST(TileRuleSolver, HashesAndNoiseEqualTheGoldenTable){
    using tilerules::RandomPurpose;
    EXPECT_EQ(tilerules::ruleHash(0, 0, RandomPurpose::Chance, 0, 0, 0), 2538610629u);
    EXPECT_EQ(tilerules::ruleHash(7, 2839104417u, RandomPurpose::Chance, 0, 0, 0), 2621872506u);
    EXPECT_EQ(tilerules::ruleHash(7, 2839104417u, RandomPurpose::Pick, 0, 5, -3), 410078762u);
    EXPECT_EQ(tilerules::ruleHash(7, 2839104417u, RandomPurpose::Pick, 5, 5, -3), 4029590615u);
    EXPECT_EQ(tilerules::ruleHash(7, 77120934u, RandomPurpose::JitterX, 0, -1, -1), 2187627919u);
    EXPECT_EQ(tilerules::ruleHash(123456789u, 5120377u, RandomPurpose::JitterY, 7, -1000, 2000), 2619892559u);
    EXPECT_EQ(tilerules::ruleHash(0xffffffffu, 91822u, RandomPurpose::Chance, 0, INT32_MAX, INT32_MIN), 2366301210u);
    EXPECT_EQ(tilerules::ruleStroke(2839104417u, RandomPurpose::Pick, 5), 3241208548u);

    EXPECT_EQ(tilerules::valueNoise(9, 6, 2, 0, 0), 24318u);
    EXPECT_EQ(tilerules::valueNoise(9, 6, 2, 5, -3), 26868u);
    EXPECT_EQ(tilerules::valueNoise(9, 6, 2, -7, 11), 45907u);
    EXPECT_EQ(tilerules::valueNoise(0, 1, 1, 3, 4), 43647u);
    EXPECT_EQ(tilerules::valueNoise(42, 8, 4, 100, -100), 40185u);
    EXPECT_EQ(tilerules::valueNoise(42, 8, 4, -1, -1), 44696u);
    EXPECT_EQ(tilerules::valueNoise(0xdeadbeefu, 16, 3, INT32_MAX, INT32_MIN), 25549u);
    EXPECT_EQ(tilerules::valueNoise(1, 3, 1, 1, 1), 48204u);
}

// R19, R20, R21: picks and jitter come from the rule's salt and the cell (golden from the reference)
TEST(TileRuleSolver, PicksAndJitterFollowTheGoldenTable){
    const TileRulesData rules = solverRules(solverDoc(solverGroup(
        R"({"id": 12, "salt": 2839104417, "pattern": ["Solid"], "tiles": [52, {"tile": 53, "weight": 0.25}], "jitter": {"x": [-2, 2], "y": [0, 3]}})")));
    EXPECT_EQ(solverRun(rules, solverValues({"########"}, -3, 0), solverTileset(), {}, {}, nullptr, 7).entries,
              (Lines{"-3,0 52@-2,0/0", "-2,0 52@2,2/0", "-1,0 53@2,0/0", "0,0 52@-1,2/0", "1,0 52@-1,2/0", "2,0 52@-1,3/0", "3,0 52@-1,3/0", "4,0 52@0,3/0"}));
}

// R19, O5: the art follows the salt, not the id, the position in the list or the group
TEST(TileRuleSolver, RandomnessDependsOnTheSaltOnly){
    const std::string rule = R"("pattern": ["Solid"], "tiles": [1, 2, 3, 4], "chance": 0.6})";
    const TileCells values = solverValues({"################", "################"});
    const Lines first = solverRun(solverRules(solverDoc(solverGroup(R"({"id": 5, "salt": 99, )" + rule))), values, solverTileset()).entries;
    const Lines moved = solverRun(solverRules(solverDoc(R"({"name": "Other", "rules": []}, )" + solverGroup(R"({"id": 70, "salt": 99, )" + rule))), values, solverTileset()).entries;
    EXPECT_EQ(first, moved);
    const Lines resalted = solverRun(solverRules(solverDoc(solverGroup(R"({"id": 5, "salt": 100, )" + rule))), values, solverTileset()).entries;
    EXPECT_NE(first, resalted);
    const Lines reseeded = solverRun(solverRules(solverDoc(solverGroup(R"({"id": 5, "salt": 99, )" + rule))), values, solverTileset(), {}, {}, nullptr, 8).entries;
    EXPECT_NE(first, reseeded) << "the layer's seed re-rolls";
}

// R18, D5: chance 0.3 over 100,000 cells lands within 1 % of 30 %
TEST(TileRuleSolver, ChanceLandsOnItsRate){
    const TileRulesData rules = solverRules(solverDoc(solverGroup(R"({"id": 1, "salt": 1234567, "pattern": ["."], "tiles": [1], "chance": 0.3})")));
    const TilesetData tileset = solverTileset();
    tilerules::SolveContext ctx{rules, 0, tileset};
    ctx.seed = 7;
    std::vector<TileCellEntry> out;
    ASSERT_TRUE(tilerules::solveEntries(TileCells(), ctx, CellRect::of(CellCoord{0, 0}, CellCoord{399, 249}), out));
    EXPECT_EQ(out.size(), 29983u) << "the reference's count";
    EXPECT_NEAR((double)out.size() / 100000.0, 0.3, 0.01);
    EXPECT_TRUE(tilerules::chancePasses(9999, 1.0f));
    EXPECT_FALSE(tilerules::chancePasses(0, 0.0f));
    EXPECT_TRUE(tilerules::chancePasses(2999, 0.3f));
    EXPECT_FALSE(tilerules::chancePasses(3000, 0.3f));
}

// R18: the noise gate passes where the noise is below its coverage
TEST(TileRuleSolver, NoiseGatesByCoverage){
    const auto count = [](float coverage){
        const TileRulesData rules = solverRules(solverDoc(solverGroup(R"({"id": 1, "salt": 1, "pattern": ["."], "tiles": [1], "noise": {"scale": 6, "octaves": 2, "seed": 9, "coverage": )" +
                                                                    std::to_string(coverage) + "}}")));
        const TilesetData tileset = solverTileset();
        tilerules::SolveContext ctx{rules, 0, tileset};
        std::vector<TileCellEntry> out;
        EXPECT_TRUE(tilerules::solveEntries(TileCells(), ctx, CellRect::of(CellCoord{-50, -50}, CellCoord{49, 49}), out));
        size_t below = 0;
        for (int y = -50; y < 50; y++){
            for (int x = -50; x < 50; x++)
                below += (double)tilerules::valueNoise(9, 6, 2, x, y) < (double)coverage * 65536.0;
        }
        EXPECT_EQ(out.size(), below) << coverage;
        return out.size();
    };
    EXPECT_EQ(count(0.0f), 0u);
    const size_t half = count(0.5f);
    EXPECT_GT(half, 1000u);
    EXPECT_LT(half, 9000u);
    EXPECT_EQ(count(1.0f), 10000u);
}

// ---- AC10: coverage and explain

namespace {

    // block_3x3's pieces: corners, edges, centre (R29's order)
    const char* const kBlockRules = R"(
        {"id": 1, "salt": 1, "piece": "corner_nw", "pattern": [". !Solid .", "!Solid Solid .", ". . ."], "tiles": [1]},
        {"id": 2, "salt": 2, "piece": "corner_ne", "pattern": [". !Solid .", ". Solid !Solid", ". . ."], "tiles": [2]},
        {"id": 3, "salt": 3, "piece": "corner_sw", "pattern": [". . .", "!Solid Solid .", ". !Solid ."], "tiles": [3]},
        {"id": 4, "salt": 4, "piece": "corner_se", "pattern": [". . .", ". Solid !Solid", ". !Solid ."], "tiles": [4]},
        {"id": 5, "salt": 5, "piece": "edge_n", "pattern": [". !Solid .", ". Solid .", ". . ."], "tiles": [5]},
        {"id": 6, "salt": 6, "piece": "edge_s", "pattern": [". . .", ". Solid .", ". !Solid ."], "tiles": [6]},
        {"id": 7, "salt": 7, "piece": "edge_w", "pattern": [". . .", "!Solid Solid .", ". . ."], "tiles": [7]},
        {"id": 8, "salt": 8, "piece": "edge_e", "pattern": [". . .", ". Solid !Solid", ". . ."], "tiles": [8]},
        {"id": 9, "salt": 9, "piece": "centre", "pattern": ["Solid"], "tiles": [9]})";

}

// R27: coverage lists exactly the cells left without a tile when three rules are removed
TEST(TileRuleSolver, CoverageListsExactlyTheUncoveredCells){
    TileRulesData rules = solverRules(solverDoc(solverGroup(kBlockRules)));
    const TilesetData tileset = solverTileset();
    const TileCells values = solverValues({"####", "####", "####"});
    tilerules::SolveContext ctx{rules, 0, tileset};
    tilerules::Coverage complete = tilerules::coverage(values, ctx, tilerules::solveRegion(values, ctx));
    EXPECT_EQ(complete.valueCells, 12u);
    EXPECT_TRUE(complete.noTileForValue.empty());
    for (int id : {6, 7, 9})
        ASSERT_TRUE(rules.removeRule(id));
    const tilerules::Coverage partial = tilerules::coverage(values, ctx, tilerules::solveRegion(values, ctx));
    ASSERT_EQ(partial.noTileForValue.size(), 1u);
    const tilerules::CoverageValue& solid = partial.noTileForValue[0];
    EXPECT_EQ(solid.value, 1);
    EXPECT_EQ(solid.name, "Solid");
    EXPECT_EQ(solid.count, 5u);
    EXPECT_EQ(solid.cells, (std::vector<CellCoord>{{1, 0}, {2, 0}, {0, 1}, {1, 1}, {2, 1}}));
    const tilerules::Coverage limited = tilerules::coverage(values, ctx, tilerules::solveRegion(values, ctx), 2);
    EXPECT_EQ(limited.noTileForValue[0].count, 5u);
    EXPECT_EQ(limited.noTileForValue[0].cells.size(), 2u);
}

// R28: explain lists the rules that drew a cell; for one rule, the first failing pattern cell and
// the value read there, a failing filter, or the rule that masked it
TEST(TileRuleSolver, ExplainNamesTheFailingPatternCellAndTheValueRead){
    const TileRulesData rules = solverRules(solverDoc(solverGroup(std::string(kBlockRules) +
        R"(, {"id": 10, "salt": 10, "pattern": ["Solid"], "tiles": [11], "every": {"x": 2, "y": 1}}, {"id": 11, "salt": 11, "enabled": false, "pattern": ["Solid"], "tiles": [12]})")));
    const TilesetData tileset = solverTileset();
    const TileCells values = solverValues({"####", "####", "####"});
    tilerules::SolveContext ctx{rules, 0, tileset};

    const tilerules::Explanation corner = tilerules::explain(values, ctx, CellCoord{0, 0});
    EXPECT_EQ(corner.value, 1);
    ASSERT_EQ(corner.rules.size(), 1u);
    EXPECT_EQ(corner.rules[0].ruleId, 3);
    ASSERT_EQ(corner.rules[0].entries.size(), 1u);
    EXPECT_EQ(cellValueTile(corner.rules[0].entries[0].value), 3);

    const tilerules::Explanation edge = tilerules::explain(values, ctx, CellCoord{1, 1}, 5);
    EXPECT_TRUE(edge.rule.found);
    EXPECT_FALSE(edge.rule.matched);
    EXPECT_EQ(edge.rule.failure, "pattern");
    EXPECT_EQ(edge.rule.failedCell, (CellCoord{1, 2}));
    EXPECT_EQ(edge.rule.patternRow, 0);
    EXPECT_EQ(edge.rule.patternColumn, 1);
    EXPECT_EQ(edge.rule.valueRead, 1);
    EXPECT_EQ(edge.rule.expected, "!Solid");

    const tilerules::Explanation masked = tilerules::explain(values, ctx, CellCoord{0, 0}, 6);
    EXPECT_TRUE(masked.rule.matched);
    EXPECT_EQ(masked.rule.maskedBy, 3);
    EXPECT_EQ(tilerules::explain(values, ctx, CellCoord{1, 1}, 10).rule.failure, "every");
    EXPECT_EQ(tilerules::explain(values, ctx, CellCoord{1, 1}, 11).rule.inactive, "rule_disabled");
    EXPECT_FALSE(tilerules::explain(values, ctx, CellCoord{1, 1}, 999).rule.found);
    // outside: fail names the outside
    const CellRect bounds = CellRect::of(CellCoord{0, 0}, CellCoord{3, 2});
    const TileRulesData failing = solverRules(solverDoc(solverGroup(kBlockRules), "fail"));
    tilerules::SolveContext bounded{failing, 0, tileset};
    bounded.bounded = true;
    bounded.bounds = bounds;
    const tilerules::Explanation outside = tilerules::explain(values, bounded, CellCoord{0, 2}, 1);
    EXPECT_EQ(outside.rule.failure, "outside");
    EXPECT_EQ(outside.rule.failedCell, (CellCoord{0, 3}));
}

// ---- AC29: the solver budgets (R86, R87), enforced through perfSlack()

TEST(TileRuleSolver, BudgetsOfAFullAndALocalSolve){
    const TileRulesData rules = solverRules(solverDoc(solverGroup(solverBlob47Rules())));
    ASSERT_EQ(rules.layers[0].groups[0].rules.size(), 48u);
    const TilesetData tileset = solverTileset();
    TileCells values(32);
    for (int y = 0; y < 256; y++){
        for (int x = 0; x < 256; x++){
            if (tilerules::valueNoise(1, 8, 2, x, y) < 32768)
                values.setTerrainValue(CellCoord{x, y}, 1);
        }
    }
    const auto compiled = tilerules::compile(rules, 0, {});
    tilerules::SolveContext ctx{rules, 0, tileset};
    ctx.compiled = compiled.get();
    const CellRect all = CellRect::of(CellCoord{0, 0}, CellCoord{255, 255});

    // R86: a 256 x 256 layer, one thread, <= 30 ms desktop (the best of 3)
    double fullMs = 1e30;
    TileEntries out(32);
    for (int round = 0; round < 3; round++){
        TileEntries fresh(32);
        const SolverClock::time_point start = SolverClock::now();
        ASSERT_TRUE(tilerules::solve(values, ctx, all, fresh));
        fullMs = std::min(fullMs, solverMicros(start, 1) / 1000.0);
        out = fresh;
    }
    ASSERT_GT(out.entryCount(), 20000u);

    // R87: one changed cell re-solves in <= 50 us; a 1,000-cell box in <= 3 ms
    std::mt19937 random(3);
    constexpr int repeats = 200;
    double oneUs = 1e30;
    for (int round = 0; round < 3; round++){
        const SolverClock::time_point start = SolverClock::now();
        for (int i = 0; i < repeats; i++){
            const CellCoord cell{(int32_t)(random() % 250) + 3, (int32_t)(random() % 250) + 3};
            values.setTerrainValue(cell, values.getTerrainValue(cell) ? 0 : 1);
            tilerules::solve(values, ctx, tilerules::affected(rules, 0, CellRect::of(cell, cell)), out);
        }
        oneUs = std::min(oneUs, solverMicros(start, repeats));
    }
    double boxMs = 1e30;
    for (int round = 0; round < 3; round++){
        const CellCoord corner{(int32_t)(random() % 200) + 10, (int32_t)(random() % 200) + 10};
        const CellRect box = CellRect::of(corner, CellCoord{corner.x + 31, corner.y + 31});
        ASSERT_GE(box.area(), 1000);
        for (int64_t y = box.minY; y <= box.maxY; y++){
            for (int64_t x = box.minX; x <= box.maxX; x++)
                values.setTerrainValue(CellCoord{(int32_t)x, (int32_t)y}, (uint8_t)(random() % 2));
        }
        const SolverClock::time_point start = SolverClock::now();
        tilerules::solve(values, ctx, tilerules::affected(rules, 0, box), out);
        boxMs = std::min(boxMs, solverMicros(start, 1) / 1000.0);
    }
    std::printf("[bench] tile rules: full solve of 256x256, 48 rules %.2f ms (budget 30 ms desktop); one-cell change %.2f us (budget 50 us); "
                "1,000-cell box %.3f ms (budget 3 ms)\n", fullMs, oneUs, boxMs);
    const double slack = testsupport::perfSlack();
    if (slack > 0.0){
        EXPECT_LT(fullMs, 30.0 * slack);
        EXPECT_LT(oneUs, 50.0 * slack);
        EXPECT_LT(boxMs, 3.0 * slack);
    }
}

}  // namespace TileRuleSolverTest_cpp
