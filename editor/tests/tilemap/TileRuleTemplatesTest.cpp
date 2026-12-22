// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

// AC5 (docs/specs/S106-level-design.md O5, R19, R29, R30, R31, §6.6): editor/tilemap/TileRuleTemplates.
//
// - Goldens of the four templates on a fixture sheet. The goldens were written by an independent
//   script from S50's layout tables and §6.6's rules (the mask -> pattern mapping, the corner filter,
//   the order), not by this code.
// - Regeneration keeps each surviving piece's id, salt and hand-added alternatives.
// - Stable art (O5, R19): duplicating a rule, moving a rule between groups, reordering groups,
//   applying a template again and renumbering every id (a paste into another asset) leave the art of
//   every cell the edit did not affect unchanged. Red control: a salt derived from the rule's id
//   (ruleStroke((uint32_t)rule.id, ...) in TileRuleSolver.cpp) fails RenumberedIdsKeepTheArt, one
//   derived from the list position (ruleStroke((uint32_t)order, ...)) fails the move and reorder
//   cases of EditsKeepUntouchedArt.
// - from_terrain_set gives the terrain solver's tiles on fixtures where every mask has an exact tile
//   (blob and sides); a dual-grid set is refused; the terrain set is untouched.
// - remap maps values and shifts tiles, gives the copies new ids and salts, and fails whole on a
//   shifted tile the sheet lacks.

#include "tilemap/TileRuleTemplates.h"

#include "tilemap/TerrainSolver.h"
#include "tilemap/TerrainTemplates.h"
#include "tilemap/TileCells.h"
#include "tilemap/TileRuleSolver.h"
#include "tilemap/TileRules.h"

#include <gtest/gtest.h>

#include <map>
#include <random>
#include <set>
#include <string>
#include <vector>

namespace TileRuleTemplatesTest_cpp {

using namespace jasperengine;
using namespace jasperengine::editor::tilemap;

namespace {

    constexpr int kColumns = 12;

    // 12 x 11 tiles of one texture source, id = row * 12 + column: blob_47 at (0, 0), sides_16 at
    // (7, 0), block_3x3 at (7, 4), blob_47_godot at (0, 7)
    TilesetData templateSheet() {
        TilesetData data;
        data.tileWidth = 16;
        data.tileHeight = 16;
        TilesetSource source;
        source.id = 0;
        source.kind = TilesetSourceKind::Texture;
        data.sources.push_back(source);
        for (int row = 0; row < 11; row++) {
            for (int column = 0; column < kColumns; column++) data.addTile(0, column, row);
        }
        return data;
    }

    int32_t sheetId(int column, int row) {
        return row * kColumns + column;
    }

    // values V = 1, O = 2; one rule layer
    TileRulesData templateRules() {
        TileRulesData data;
        std::vector<TilesetProblem> problems;
        EXPECT_TRUE(tilerules::parse(R"({"version": 1, "values": [{"value": 1, "name": "V"}, {"value": 2, "name": "O"}], "layers": [{"name": "Walls"}]})", data, problems));
        return data;
    }

    struct Salts {
        std::mt19937 random{20261129u};
        SaltSource source() {
            return [this]() { return (uint32_t)random(); };
        }
    };

    // "piece tiles | row / row / row"
    std::vector<std::string> groupLines(const TileRulesData& data, int layer, const std::string& group) {
        std::vector<std::string> lines;
        const int index = data.findGroup(layer, group);
        if (index < 0) return lines;
        for (const TileRule& rule : data.layers[(size_t)layer].groups[(size_t)index].rules) {
            std::string tiles;
            for (const TileRuleTile& tile : rule.tiles) tiles += (tiles.empty() ? "" : ",") + std::to_string(tile.tile.id);
            std::string rows;
            for (int row = 0; row < rule.pattern.side; row++) {
                std::string text;
                for (int column = 0; column < rule.pattern.side; column++) text += (column ? " " : "") + tilerules::patternToken(data, rule.pattern.at(row, column));
                rows += (row ? " / " : "") + text;
            }
            lines.push_back(rule.piece + " " + tiles + " | " + rows);
        }
        return lines;
    }

    void expectTemplate(RuleTemplate kind, int32_t origin, const std::vector<std::string>& golden) {
        TileRulesData data = templateRules();
        const int firstId = data.nextId;
        Salts salts;
        RuleTemplateOptions options;
        options.kind = kind;
        options.originTile = origin;
        options.value = 1;
        std::vector<TilesetProblem> problems;
        ASSERT_TRUE(applyRuleTemplate(data, 0, "Ground", templateSheet(), options, salts.source(), problems)) << (problems.empty() ? "" : problems[0].message);
        EXPECT_EQ(groupLines(data, 0, "Ground"), golden);
        const TileRuleGroup& group = data.layers[0].groups[0];
        EXPECT_EQ(group.templateRef.name, ruleTemplateName(kind));
        EXPECT_EQ(group.templateRef.value, "V");
        EXPECT_EQ(sheetId(group.templateRef.originX, group.templateRef.originY), origin);
        std::set<uint32_t> distinct;
        for (size_t i = 0; i < group.rules.size(); i++) {
            EXPECT_EQ(group.rules[i].id, firstId + (int)i) << "new rules take the next ids in order";
            distinct.insert(group.rules[i].salt);
        }
        EXPECT_EQ(distinct.size(), group.rules.size()) << "every rule has its own salt";
        std::vector<TilesetProblem> invalid;
        tilerules::validate(data, invalid);
        EXPECT_TRUE(invalid.empty()) << invalid[0].kind << ": " << invalid[0].message;
    }

    // ---- art: per cell, the drawn tiles top first (value, offset, alpha), the rule order left out
    using Art = std::map<std::pair<int32_t, int32_t>, std::vector<std::string>>;

    Art solveArt(const TileRulesData& rules, const TileCells& values, const TilesetData& tileset, const CellRect& region) {
        tilerules::SolveContext ctx{rules, 0, tileset};
        ctx.seed = 11;
        std::vector<TileCellEntry> entries;
        EXPECT_TRUE(tilerules::solveEntries(values, ctx, region, entries));
        Art art;
        for (const TileCellEntry& item : entries) {
            const TileEntry& e = item.entry;
            art[{item.cell.x, item.cell.y}].push_back(std::to_string(e.value) + "@" + std::to_string(e.offsetX) + "," + std::to_string(e.offsetY) + "a" + std::to_string(e.alpha));
        }
        return art;
    }

    // the cells where the rule with that id added tiles
    std::set<std::pair<int32_t, int32_t>> cellsOfRule(const TileRulesData& rules, const TileCells& values, const TilesetData& tileset, const CellRect& region, int id) {
        std::set<std::pair<int32_t, int32_t>> cells;
        tilerules::SolveContext ctx{rules, 0, tileset};
        ctx.seed = 11;
        for (int32_t y = region.minY; y <= region.maxY; y++) {
            for (int32_t x = region.minX; x <= region.maxX; x++) {
                const tilerules::Explanation why = tilerules::explain(values, ctx, CellCoord{x, y});
                for (const tilerules::ExplainedRule& rule : why.rules) {
                    if (rule.ruleId == id) cells.insert({x, y});
                }
            }
        }
        return cells;
    }

    // every cell outside `affected` draws the same
    void expectSameArt(const Art& before, const Art& after, const std::set<std::pair<int32_t, int32_t>>& affected, const char* edit) {
        std::set<std::pair<int32_t, int32_t>> cells;
        for (const auto& [cell, unused] : before) cells.insert(cell);
        for (const auto& [cell, unused] : after) cells.insert(cell);
        size_t compared = 0, differing = 0;
        for (const auto& cell : cells) {
            if (affected.count(cell)) continue;
            compared++;
            const auto a = before.find(cell), b = after.find(cell);
            const std::vector<std::string> empty;
            if ((a == before.end() ? empty : a->second) != (b == after.end() ? empty : b->second)) differing++;
        }
        EXPECT_GT(compared, 50u) << edit;
        EXPECT_EQ(differing, 0u) << edit << ": cells the edit did not touch changed their art";
    }

    // a 28 x 18 grid of V cells, about half full, with blobs and runs
    TileCells artValues() {
        TileCells cells;
        std::mt19937 random(77u);
        for (int y = 0; y < 18; y++) {
            for (int x = 0; x < 28; x++) {
                if ((random() % 100) < 52 || (y < 3)) cells.setTerrainValue(CellCoord{x, y}, 1);
            }
        }
        return cells;
    }

    // Ground: blob_47_godot (one tile per piece). Deco: decorations on empty cells with V below,
    // random by chance, by pick and by jitter, none with stop, so the salts decide their art.
    TileRulesData artRules(Salts& salts) {
        TileRulesData data = templateRules();
        RuleTemplateOptions options;
        options.kind = RuleTemplate::Blob47Godot;
        options.originTile = sheetId(0, 7);
        options.value = 1;
        std::vector<TilesetProblem> problems;
        EXPECT_TRUE(applyRuleTemplate(data, 0, "Ground", templateSheet(), options, salts.source(), problems));
        TileRulesData deco;
        EXPECT_TRUE(tilerules::parse(R"({"version": 1, "values": [{"value": 1, "name": "V"}, {"value": 2, "name": "O"}], "layers": [{"name": "Walls", "groups": [
            {"name": "Deco", "rules": [
              {"id": 0, "salt": 1, "pattern": [". . .", ". _ .", ". V ."], "stop": false, "tiles": [100, 101, 102], "chance": 0.5},
              {"id": 1, "salt": 2, "pattern": [". . .", ". _ .", ". V ."], "stop": false, "tiles": [103, {"tile": 104, "weight": 2}], "chance": 0.4, "jitter": {"x": [-3, 3], "y": [0, 2]}},
              {"id": 2, "salt": 3, "pattern": ["_ _ _", ". _ .", ". V ."], "stop": false, "tiles": [105, 106, 107, 108], "chance": 0.6},
              {"id": 3, "salt": 4, "pattern": ["_"], "stop": false, "tiles": [109, 110], "chance": 0.15}
            ]}]}]})",
                                     deco, problems));
        TileRuleGroup group = deco.layers[0].groups[0];
        for (TileRule& rule : group.rules) {
            rule.id = data.nextId++;
            rule.salt = salts.source()();
        }
        data.layers[0].groups.push_back(group);
        return data;
    }

    CellRect artRegion() {
        return CellRect{-1, -1, 28, 19};
    }

    int ruleIdAt(const TileRulesData& data, const std::string& group, size_t index) {
        return data.layers[0].groups[(size_t)data.findGroup(0, group)].rules[index].id;
    }

}

// ---- goldens (§6.6)

TEST(TileRuleTemplates, GoldenBlob47) {
    expectTemplate(RuleTemplate::Blob47, sheetId(0, 0), {
        "blob_117 25 | !V V !V / V V V / V V !V", "blob_119 63 | !V V V / V V V / V V !V", "blob_125 29 | !V V !V / V V V / V V V",
        "blob_127 40 | !V V V / V V V / V V V", "blob_213 50 | V V !V / V V V / !V V !V", "blob_215 64 | V V V / V V V / !V V !V",
        "blob_221 28 | V V !V / V V V / !V V V", "blob_223 15 | V V V / V V V / !V V V", "blob_245 53 | V V !V / V V V / V V !V",
        "blob_247 41 | V V V / V V V / V V !V", "blob_253 37 | V V !V / V V V / V V V", "blob_85 26 | !V V !V / V V V / !V V !V",
        "blob_87 14 | !V V V / V V V / !V V !V", "blob_93 62 | !V V !V / V V V / !V V V", "blob_95 51 | !V V V / V V V / !V V V",
        "blob_113 38 | !V V . / V V !V / V V .", "blob_116 4 | . !V . / V V V / V V !V", "blob_124 3 | . !V . / V V V / V V V",
        "blob_197 75 | V V !V / V V V / . !V .", "blob_199 49 | V V V / V V V / . !V .", "blob_209 42 | V V . / V V !V / !V V .",
        "blob_21 17 | . V !V / !V V V / . V !V", "blob_23 48 | . V V / !V V V / . V !V", "blob_241 16 | V V . / V V !V / V V .",
        "blob_29 24 | . V !V / !V V V / . V V", "blob_31 36 | . V V / !V V V / . V V", "blob_69 76 | !V V !V / V V V / . !V .",
        "blob_71 27 | !V V V / V V V / . !V .", "blob_81 54 | !V V . / V V !V / !V V .", "blob_84 61 | . !V . / V V V / !V V !V",
        "blob_92 2 | . !V . / V V V / !V V V", "blob_112 30 | . !V . / V V !V / V V .", "blob_193 65 | V V . / V V !V / . !V .",
        "blob_20 13 | . !V . / !V V V / . V !V", "blob_28 39 | . !V . / !V V V / . V V", "blob_5 60 | . V !V / !V V V / . !V .",
        "blob_65 78 | !V V . / V V !V / . !V .", "blob_7 74 | . V V / !V V V / . !V .", "blob_80 5 | . !V . / V V !V / !V V .",
        "blob_0 0,6,72 | . !V . / !V V !V / . !V .", "blob_1 73 | . V . / !V V !V / . !V .", "blob_16 12 | . !V . / !V V !V / . V .",
        "blob_17 66 | . V . / !V V !V / . V .", "blob_4 1 | . !V . / !V V V / . !V .", "blob_64 18 | . !V . / V V !V / . !V .",
        "blob_68 77 | . !V . / V V V / . !V .", "full 52 | V V V / V V V / V V V",
    });
}

TEST(TileRuleTemplates, GoldenBlob47Godot) {
    expectTemplate(RuleTemplate::Blob47Godot, sheetId(0, 7), {
        "blob_117 124 | !V V !V / V V V / V V !V", "blob_119 105 | !V V V / V V V / V V !V", "blob_125 93 | !V V !V / V V V / V V V",
        "blob_127 101 | !V V V / V V V / V V V", "blob_213 88 | V V !V / V V V / !V V !V", "blob_215 130 | V V V / V V V / !V V !V",
        "blob_221 118 | V V !V / V V V / !V V V", "blob_223 113 | V V V / V V V / !V V V", "blob_245 107 | V V !V / V V V / V V !V",
        "blob_247 114 | V V V / V V V / V V !V", "blob_253 102 | V V !V / V V V / V V V", "blob_85 98 | !V V !V / V V V / !V V !V",
        "blob_87 91 | !V V V / V V V / !V V !V", "blob_93 127 | !V V !V / V V V / !V V V", "blob_95 116 | !V V V / V V V / !V V V",
        "blob_113 103 | !V V . / V V !V / V V .", "blob_116 90 | . !V . / V V V / V V !V", "blob_124 94 | . !V . / V V V / V V V",
        "blob_197 126 | V V !V / V V V / . !V .", "blob_199 129 | V V V / V V V / . !V .", "blob_209 115 | V V . / V V !V / !V V .",
        "blob_21 97 | . V !V / !V V V / . V !V", "blob_23 112 | . V V / !V V V / . V !V", "blob_241 119 | V V . / V V !V / V V .",
        "blob_29 100 | . V !V / !V V V / . V V", "blob_31 104 | . V V / !V V V / . V V", "blob_69 110 | !V V !V / V V V / . !V .",
        "blob_71 125 | !V V V / V V V / . !V .", "blob_81 99 | !V V . / V V !V / !V V .", "blob_84 86 | . !V . / V V V / !V V !V",
        "blob_92 89 | . !V . / V V V / !V V V", "blob_112 95 | . !V . / V V !V / V V .", "blob_193 131 | V V . / V V !V / . !V .",
        "blob_20 85 | . !V . / !V V V / . V !V", "blob_28 92 | . !V . / !V V V / . V V", "blob_5 109 | . V !V / !V V V / . !V .",
        "blob_65 111 | !V V . / V V !V / . !V .", "blob_7 128 | . V V / !V V V / . !V .", "blob_80 87 | . !V . / V V !V / !V V .",
        "blob_0 120 | . !V . / !V V !V / . !V .", "blob_1 108 | . V . / !V V !V / . !V .", "blob_16 84 | . !V . / !V V !V / . V .",
        "blob_17 96 | . V . / !V V !V / . V .", "blob_4 121 | . !V . / !V V V / . !V .", "blob_64 123 | . !V . / V V !V / . !V .",
        "blob_68 122 | . !V . / V V V / . !V .", "full 117 | V V V / V V V / V V V",
    });
}

TEST(TileRuleTemplates, GoldenSides16) {
    expectTemplate(RuleTemplate::Sides16, sheetId(7, 0), {
        "sides_0 7 | . !V . / !V V !V / . !V .", "sides_1 8 | . V . / !V V !V / . !V .", "sides_10 33 | . !V . / V V V / . !V .",
        "sides_11 34 | . V . / V V V / . !V .", "sides_12 43 | . !V . / V V !V / . V .", "sides_13 44 | . V . / V V !V / . V .",
        "sides_14 45 | . !V . / V V V / . V .", "sides_2 9 | . !V . / !V V V / . !V .", "sides_3 10 | . V . / !V V V / . !V .",
        "sides_4 19 | . !V . / !V V !V / . V .", "sides_5 20 | . V . / !V V !V / . V .", "sides_6 21 | . !V . / !V V V / . V .",
        "sides_7 22 | . V . / !V V V / . V .", "sides_8 31 | . !V . / V V !V / . !V .", "sides_9 32 | . V . / V V !V / . !V .",
        "full 46 | . V . / V V V / . V .",
    });
}

TEST(TileRuleTemplates, GoldenBlock3x3) {
    expectTemplate(RuleTemplate::Block3x3, sheetId(7, 4), {
        "corner_ne 57 | . !V . / . V !V / . . .", "corner_nw 55 | . !V . / !V V . / . . .", "corner_se 81 | . . . / . V !V / . !V .",
        "corner_sw 79 | . . . / !V V . / . !V .", "edge_e 69 | . . . / . V !V / . . .", "edge_n 56 | . !V . / . V . / . . .",
        "edge_s 80 | . . . / . V . / . !V .", "edge_w 67 | . . . / !V V . / . . .", "full 68 | V",
    });
}

TEST(TileRuleTemplates, OuterValueTakesThePlaceOfNot) {
    TileRulesData data = templateRules();
    Salts salts;
    RuleTemplateOptions options;
    options.kind = RuleTemplate::Block3x3;
    options.originTile = sheetId(7, 4);
    options.value = 1;
    options.outer = 2;
    std::vector<TilesetProblem> problems;
    ASSERT_TRUE(applyRuleTemplate(data, 0, "Ground", templateSheet(), options, salts.source(), problems));
    EXPECT_EQ(groupLines(data, 0, "Ground"), (std::vector<std::string>{
        "corner_ne 57 | . O . / . V O / . . .", "corner_nw 55 | . O . / O V . / . . .", "corner_se 81 | . . . / . V O / . O .",
        "corner_sw 79 | . . . / O V . / . O .", "edge_e 69 | . . . / . V O / . . .", "edge_n 56 | . O . / . V . / . . .",
        "edge_s 80 | . . . / . V . / . O .", "edge_w 67 | . . . / O V . / . . .", "full 68 | V"}));
    EXPECT_EQ(data.layers[0].groups[0].templateRef.outer, "O");
}

TEST(TileRuleTemplates, RefusalsChangeNothing) {
    const TilesetData sheet = templateSheet();
    TileRulesData data = templateRules();
    Salts salts;
    std::vector<TilesetProblem> problems;
    // a group no template made
    TileRuleGroup handMade;
    handMade.name = "Ground";
    handMade.rules.emplace_back();
    handMade.rules.back().id = data.nextId++;
    data.layers[0].groups.push_back(handMade);
    const std::string before = tilerules::write(data);
    RuleTemplateOptions options;
    options.kind = RuleTemplate::Block3x3;
    options.originTile = sheetId(7, 4);
    options.value = 1;
    EXPECT_FALSE(applyRuleTemplate(data, 0, "Ground", sheet, options, salts.source(), problems));
    ASSERT_FALSE(problems.empty());
    EXPECT_EQ(problems.back().kind, "duplicate_name");
    // a block running off the sheet
    options.originTile = sheetId(10, 9);
    EXPECT_FALSE(applyRuleTemplate(data, 0, "Edge", sheet, options, salts.source(), problems));
    EXPECT_EQ(problems.back().kind, "unknown_tile");
    // a value the table lacks, a rule layer the asset lacks
    options.originTile = sheetId(7, 4);
    options.value = 9;
    EXPECT_FALSE(applyRuleTemplate(data, 0, "Edge", sheet, options, salts.source(), problems));
    EXPECT_EQ(problems.back().kind, "unknown_value");
    options.value = 1;
    EXPECT_FALSE(applyRuleTemplate(data, 3, "Edge", sheet, options, salts.source(), problems));
    EXPECT_EQ(problems.back().kind, "unknown_rule_layer");
    EXPECT_EQ(tilerules::write(data), before);
}

// ---- R29 regeneration

TEST(TileRuleTemplates, RegenerationKeepsIdSaltAndExtraTiles) {
    const TilesetData sheet = templateSheet();
    TileRulesData data = templateRules();
    Salts salts;
    RuleTemplateOptions options;
    options.kind = RuleTemplate::Blob47;
    options.originTile = sheetId(0, 0);
    options.value = 1;
    std::vector<TilesetProblem> problems;
    ASSERT_TRUE(applyRuleTemplate(data, 0, "Ground", sheet, options, salts.source(), problems));
    TileRuleGroup& group = data.layers[0].groups[0];
    // a hand-added alternative on the isolated piece, and a rule added by hand to the group
    TileRule* isolated = nullptr;
    for (TileRule& rule : group.rules) {
        if (rule.piece == "blob_0") isolated = &rule;
    }
    ASSERT_NE(isolated, nullptr);
    TileRuleTile extra;
    extra.tile.id = 100;
    extra.weight = 0.5f;
    isolated->tiles.push_back(extra);
    TileRule hand;
    hand.id = data.nextId++;
    hand.salt = 4242;
    hand.pattern.cells[0] = TilePatternCell{TilePatternKind::Value, 1, {}};
    hand.tiles.push_back(TileRuleTile{TileRef{110, {}}, 1.0f});
    group.rules.push_back(hand);
    std::map<std::string, std::pair<int, uint32_t>> before;
    for (const TileRule& rule : data.layers[0].groups[0].rules) {
        if (!rule.piece.empty()) before[rule.piece] = {rule.id, rule.salt};
    }
    const int nextId = data.nextId;

    // the same pieces from the other blob layout: every rule keeps its id and salt; the isolated
    // piece swaps the old template's three tiles for the new one and keeps the hand-added tile
    options.kind = RuleTemplate::Blob47Godot;
    options.originTile = sheetId(0, 7);
    ASSERT_TRUE(applyRuleTemplate(data, 0, "Ground", sheet, options, salts.source(), problems));
    const TileRuleGroup& regenerated = data.layers[0].groups[0];
    ASSERT_EQ(regenerated.rules.size(), 48u);
    for (const TileRule& rule : regenerated.rules) {
        if (rule.piece.empty()) continue;
        ASSERT_TRUE(before.count(rule.piece)) << rule.piece;
        EXPECT_EQ(rule.id, before[rule.piece].first) << rule.piece;
        EXPECT_EQ(rule.salt, before[rule.piece].second) << rule.piece;
        if (rule.piece == "blob_0") {
            ASSERT_EQ(rule.tiles.size(), 2u);
            EXPECT_EQ(rule.tiles[0].tile.id, 120);
            EXPECT_EQ(rule.tiles[1].tile.id, 100);
            EXPECT_EQ(rule.tiles[1].weight, 0.5f);
        }
    }
    EXPECT_EQ(regenerated.rules.back().id, hand.id) << "a rule without a piece stays, after the template's";
    EXPECT_EQ(regenerated.rules.back().salt, 4242u);
    EXPECT_EQ(data.nextId, nextId) << "regenerating the same pieces takes no new id";
    EXPECT_EQ(regenerated.templateRef.name, "blob_47_godot");

    // another template: only "full" survives; the others' ids stay retired
    options.kind = RuleTemplate::Block3x3;
    options.originTile = sheetId(7, 4);
    ASSERT_TRUE(applyRuleTemplate(data, 0, "Ground", sheet, options, salts.source(), problems));
    const TileRuleGroup& block = data.layers[0].groups[0];
    ASSERT_EQ(block.rules.size(), 10u);
    for (const TileRule& rule : block.rules) {
        if (rule.piece == "full") {
            EXPECT_EQ(rule.id, before["full"].first);
            EXPECT_EQ(rule.salt, before["full"].second);
        } else if (!rule.piece.empty()) {
            EXPECT_GE(rule.id, nextId) << "a new piece takes a new id, never a retired one";
        }
    }
}

// ---- O5, R19: edits keep the art of the cells they do not touch

TEST(TileRuleTemplates, EditsKeepUntouchedArt) {
    const TilesetData sheet = templateSheet();
    const TileCells values = artValues();
    const CellRect region = artRegion();
    Salts salts;
    const TileRulesData base = artRules(salts);
    const Art before = solveArt(base, values, sheet, region);
    ASSERT_GT(before.size(), 200u);

    {   // duplicate a rule: only the cells where the copy adds tiles change
        TileRulesData data = base;
        TileRule* copy = data.duplicateRule(ruleIdAt(data, "Deco", 0), salts.source()());
        ASSERT_NE(copy, nullptr);
        const int copyId = copy->id;
        expectSameArt(before, solveArt(data, values, sheet, region), cellsOfRule(data, values, sheet, region, copyId), "duplicate");
    }
    {   // move the first decoration into a new group after Deco: every later rule moves up a place
        TileRulesData data = base;
        const int deco = data.findGroup(0, "Deco");
        TileRule moved = data.layers[0].groups[(size_t)deco].rules[0];
        const std::set<std::pair<int32_t, int32_t>> touched = cellsOfRule(base, values, sheet, region, moved.id);
        data.layers[0].groups[(size_t)deco].rules.erase(data.layers[0].groups[(size_t)deco].rules.begin());
        TileRuleGroup late;
        late.name = "Late";
        late.rules.push_back(moved);
        data.layers[0].groups.push_back(late);
        expectSameArt(before, solveArt(data, values, sheet, region), touched, "move a rule between groups");
    }
    {   // reorder the groups: no cell holds tiles of both, so no cell changes
        TileRulesData data = base;
        std::swap(data.layers[0].groups[0], data.layers[0].groups[1]);
        expectSameArt(before, solveArt(data, values, sheet, region), {}, "reorder groups");
    }
    {   // apply the template again: ids, salts and art stay
        TileRulesData data = base;
        RuleTemplateOptions options;
        options.kind = RuleTemplate::Blob47Godot;
        options.originTile = sheetId(0, 7);
        options.value = 1;
        std::vector<TilesetProblem> problems;
        ASSERT_TRUE(applyRuleTemplate(data, 0, "Ground", sheet, options, salts.source(), problems));
        expectSameArt(before, solveArt(data, values, sheet, region), {}, "apply the template again");
    }
}

TEST(TileRuleTemplates, RenumberedIdsKeepTheArt) {
    // the same rules under other ids (a paste into another asset keeps each rule's salt, R19)
    const TilesetData sheet = templateSheet();
    const TileCells values = artValues();
    const CellRect region = artRegion();
    Salts salts;
    const TileRulesData base = artRules(salts);
    TileRulesData pasted = base;
    for (TileRuleGroup& group : pasted.layers[0].groups) {
        for (TileRule& rule : group.rules) rule.id += 1000;
    }
    pasted.nextId += 1000;
    expectSameArt(solveArt(base, values, sheet, region), solveArt(pasted, values, sheet, region), {}, "renumbered ids");
}

// ---- R30 from a terrain set

namespace {

    // the solver's single tile per cell, or -1 when it drew none or several
    std::map<std::pair<int32_t, int32_t>, int32_t> ruleTiles(const TileRulesData& rules, const TileCells& values, const TilesetData& tileset, const CellRect& region) {
        std::map<std::pair<int32_t, int32_t>, int32_t> tiles;
        tilerules::SolveContext ctx{rules, 0, tileset};
        std::vector<TileCellEntry> entries;
        EXPECT_TRUE(tilerules::solveEntries(values, ctx, region, entries));
        for (const TileCellEntry& item : entries) {
            const auto key = std::make_pair(item.cell.x, item.cell.y);
            tiles[key] = tiles.count(key) ? -1 : (int32_t)cellValueTile(item.entry.value);
        }
        return tiles;
    }

    void expectTerrainEquality(TerrainTemplate layout, int32_t origin, TerrainMode mode, uint8_t plane) {
        TilesetData sheet = templateSheet();
        sheet.terrainSets.push_back(TerrainSetDef{"Ground", TerrainMode::Blob, false, {TerrainDef{"V", "#5fa04e"}}});
        sheet.terrainSets.push_back(TerrainSetDef{"Edge", TerrainMode::Sides, false, {TerrainDef{"O", "#8a6a3f"}}});
        const int set = mode == TerrainMode::Blob ? 0 : 1;
        std::vector<TilesetProblem> problems;
        TerrainTemplateOptions templateOptions;
        ASSERT_TRUE(terrain::applyTemplate(sheet, set, layout, origin, templateOptions, problems));
        ASSERT_TRUE(terrain::coverage(sheet, set, false).missing.empty()) << "every mask has an exact tile";
        const TilesetData untouched = sheet;

        TileRulesData data = templateRules();
        Salts salts;
        ASSERT_TRUE(groupFromTerrainSet(data, 0, "FromSet", sheet, set, {(int)plane}, salts.source(), problems)) << (problems.empty() ? "" : problems.back().message);
        EXPECT_TRUE(sheet == untouched) << "the terrain set is left as it was";
        std::vector<TilesetProblem> invalid;
        tilerules::validate(data, invalid);
        EXPECT_TRUE(invalid.empty());

        // the plane holds the terrain's global index + 1, which is also the value's number
        TileCells store;
        std::mt19937 random(5u);
        for (int y = 0; y < 20; y++) {
            for (int x = 0; x < 30; x++) {
                if (random() % 100 < 55) store.setTerrainValue(CellCoord{x, y}, plane);
            }
        }
        const CellRect region{-1, -1, 30, 20};
        TerrainContext context;
        context.tileset = &sheet;
        TileCellPatch patch;
        TerrainReport report;
        terrain::refresh(store, context, region, patch, report);
        EXPECT_TRUE(report.noTile.empty());

        const auto byRules = ruleTiles(data, store, sheet, region);
        size_t compared = 0;
        for (int32_t y = region.minY; y <= region.maxY; y++) {
            for (int32_t x = region.minX; x <= region.maxX; x++) {
                const CellCoord cell{x, y};
                const auto found = byRules.find({x, y});
                if (store.getTerrainValue(cell) == 0) {
                    EXPECT_TRUE(found == byRules.end()) << "no tile on an empty cell at " << x << "," << y;
                    continue;
                }
                ASSERT_TRUE(found != byRules.end()) << "a tile at " << x << "," << y;
                EXPECT_EQ(found->second, (int32_t)cellValueTile(store.get(cell))) << "at " << x << "," << y;
                compared++;
            }
        }
        EXPECT_GT(compared, 250u);
    }

}

TEST(TileRuleTemplates, FromBlobTerrainSetEqualsTheTerrainSolver) {
    expectTerrainEquality(TerrainTemplate::Blob47Godot, sheetId(0, 7), TerrainMode::Blob, 1);
}

TEST(TileRuleTemplates, FromSidesTerrainSetEqualsTheTerrainSolver) {
    expectTerrainEquality(TerrainTemplate::Sides16, sheetId(7, 0), TerrainMode::Sides, 2);
}

TEST(TileRuleTemplates, FromDualGridTerrainSetIsRefused) {
    TilesetData sheet = templateSheet();
    sheet.terrainSets.push_back(TerrainSetDef{"Dual", TerrainMode::DualGrid, false, {TerrainDef{"V", "#5fa04e"}}});
    TileRulesData data = templateRules();
    const std::string before = tilerules::write(data);
    Salts salts;
    std::vector<TilesetProblem> problems;
    EXPECT_FALSE(groupFromTerrainSet(data, 0, "FromSet", sheet, 0, {1}, salts.source(), problems));
    ASSERT_FALSE(problems.empty());
    EXPECT_EQ(problems.back().kind, "invalid_peering");
    EXPECT_FALSE(problems.back().fix.empty());
    EXPECT_EQ(tilerules::write(data), before);
}

// ---- R31 duplicate and remap

TEST(TileRuleTemplates, RemapShiftsTilesAndMapsValues) {
    const TilesetData sheet = templateSheet();
    TileRulesData data = templateRules();
    Salts salts;
    RuleTemplateOptions options;
    options.kind = RuleTemplate::Block3x3;
    options.originTile = sheetId(7, 4);
    options.value = 1;
    std::vector<TilesetProblem> problems;
    ASSERT_TRUE(applyRuleTemplate(data, 0, "Ground", sheet, options, salts.source(), problems));
    const TileRuleGroup source = data.layers[0].groups[0];
    const int nextId = data.nextId;

    RuleRemapOptions remap;
    remap.layer = 0;
    remap.group = "Ground";
    remap.name = "Stone";
    remap.values = {{1, 2}};
    remap.shiftX = 0;
    remap.shiftY = -4;
    ASSERT_TRUE(duplicateAndRemap(data, sheet, remap, salts.source(), problems)) << (problems.empty() ? "" : problems.back().message);
    ASSERT_EQ(data.layers[0].groups.size(), 2u);
    EXPECT_TRUE(data.layers[0].groups[0] == source) << "the source group is unchanged";
    const TileRuleGroup& copy = data.layers[0].groups[1];
    EXPECT_EQ(copy.name, "Stone");
    EXPECT_EQ(groupLines(data, 0, "Stone"), (std::vector<std::string>{
        "corner_ne 9 | . !O . / . O !O / . . .", "corner_nw 7 | . !O . / !O O . / . . .", "corner_se 33 | . . . / . O !O / . !O .",
        "corner_sw 31 | . . . / !O O . / . !O .", "edge_e 21 | . . . / . O !O / . . .", "edge_n 8 | . !O . / . O . / . . .",
        "edge_s 32 | . . . / . O . / . !O .", "edge_w 19 | . . . / !O O . / . . .", "full 20 | O"}));
    for (size_t r = 0; r < copy.rules.size(); r++) {
        EXPECT_EQ(copy.rules[r].id, nextId + (int)r) << "copies take new ids";
        EXPECT_NE(copy.rules[r].salt, source.rules[r].salt) << "and new salts";
        EXPECT_EQ(copy.rules[r].piece, source.rules[r].piece);
    }
    EXPECT_EQ(copy.templateRef.value, "O");
    EXPECT_EQ(copy.templateRef.originX, 7);
    EXPECT_EQ(copy.templateRef.originY, 0);

    // the whole rule layer
    remap.group.clear();
    remap.name = "Walls2";
    remap.shiftY = 0;
    ASSERT_TRUE(duplicateAndRemap(data, sheet, remap, salts.source(), problems));
    ASSERT_EQ(data.layers.size(), 2u);
    EXPECT_EQ(data.layers[1].name, "Walls2");
    EXPECT_EQ(data.layers[1].groups.size(), 2u);
    std::vector<TilesetProblem> invalid;
    tilerules::validate(data, invalid);
    EXPECT_TRUE(invalid.empty()) << invalid[0].kind << ": " << invalid[0].message;

    // a shift off the sheet fails before anything changes
    const std::string before = tilerules::write(data);
    remap.group = "Ground";
    remap.name = "Off";
    remap.shiftX = 3;
    EXPECT_FALSE(duplicateAndRemap(data, sheet, remap, salts.source(), problems));
    EXPECT_EQ(problems.back().kind, "missing_tile");
    EXPECT_NE(problems.back().field.find("rule"), std::string::npos) << problems.back().field;
    EXPECT_EQ(tilerules::write(data), before);
}

}
