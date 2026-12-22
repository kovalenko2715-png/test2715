// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

// AC25's logic below the UI (docs/specs/S106-level-design.md R105, R107, R109, O5):
// editor/tilemap/TileRulesWindowLogic, what the Tile Rules window does to a document apart from
// drawing it.
//
// - The pattern grid shows one ring of ignore cells around the pattern, grows into it up to 9 x 9
//   and stores the pattern trimmed.
// - The click cycle: a left click requires the palette's choice, a second click flips it to "not",
//   a right click clears.
// - Thumbnails: each pattern cell in its value's (or group's) colour, negated cells marked; the
//   rule's tile.
// - The clipboard: pasted rules and groups get new ids from next_id and new salts (O5), values are
//   mapped by name into another asset, and a missing name refuses the whole paste.
// - R110: the rule ids by entry order agree with the solver's orders (explain).
// - R107: sceneCellsUsing counts a value's cells on the asset's Values layers, and a group's and a
//   rule layer's generated cells on its Rule layers, in a scene TilemapSystem solved.
// - Reordering, stamps cut from a sheet, the validation strip's places, which problems stop a write,
//   the delete prompt's counts and the preview's sample value.
// - TileRulesLive: on R86's asset, an edit re-solves the open scene within 100 ms (R106) and a value
//   stroke's preview costs under 1 ms a pointer event (R92), through perfSlack().

#include "tilemap/TileRulesWindowLogic.h"

#include "support/EditorTestSupport.h"

#include "Scene.h"
#include "component/GridComponent.h"
#include "component/TilemapLayerComponent.h"
#include "component/Transform.h"
#include "level/LevelLayout.h"
#include "object/tilemap/TilemapLayer.h"
#include "subsystem/TilemapSystem.h"
#include "tilemap/TileCells.h"
#include "tilemap/TileRuleNoise.h"
#include "tilemap/TileRuleSolver.h"
#include "tilemap/TileRuleTemplates.h"
#include "tilemap/TileRules.h"
#include "tilemap/TileRulesEdit.h"
#include "tilemap/TileRulesPool.h"
#include "tilemap/TilesetPool.h"
#include "tilemap/ValueBrush.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <memory>

#include <set>
#include <string>
#include <vector>

namespace TileRulesWindowTest_cpp {

using namespace jasperengine;
using namespace jasperengine::editor::tilemap;
using namespace jasperengine::editor::tilemap::ruleswindow;

namespace {

    // Solid = 1 (#8a6a3f, group Ground), Water = 2 (#3a6fd8), Sand = 3 (#c9a66b, group Ground);
    // rule layer Walls: group A with rules 1 and 2, group B with rule 3
    TileRulesData sampleRules() {
        TileRulesData data;
        std::vector<TilesetProblem> problems;
        const bool parsed = tilerules::parse(R"({"version": 1, "next_value": 4, "next_id": 10,
            "values": [{"value": 1, "name": "Solid", "color": "#8a6a3f", "group": "Ground"},
                       {"value": 2, "name": "Water", "color": "#3a6fd8"},
                       {"value": 3, "name": "Sand", "color": "#c9a66b", "group": "Ground"}],
            "layers": [{"name": "Walls", "groups": [
                {"name": "A", "rules": [
                    {"id": 1, "salt": 11, "pattern": [". _ .", ". Solid .", ". . ."], "tiles": [5]},
                    {"id": 2, "salt": 22, "pattern": ["Solid"], "tiles": [6, {"tile": 7, "weight": 0.5}], "outside": "Water"}]},
                {"name": "B", "rules": [
                    {"id": 3, "salt": 33, "pattern": ["#Ground"], "tiles": [8]}]}]}]})",
                                                 data, problems);
        EXPECT_TRUE(parsed) << (problems.empty() ? std::string() : problems.front().message);
        return data;
    }

    struct CountingSalts {
        uint32_t next = 1000;
        SaltSource source() {
            return [this]() { return next++; };
        }
    };

    std::vector<int> ruleIds(const TileRuleGroup& group) {
        std::vector<int> ids;
        for (const TileRule& rule : group.rules) ids.push_back(rule.id);
        return ids;
    }

    TilePatternCell valueCell(int value, bool negated = false) {
        TilePatternCell cell;
        cell.kind = negated ? TilePatternKind::NotValue : TilePatternKind::Value;
        cell.value = value;
        return cell;
    }

}

TEST(TileRulesWindow, PatternGridShowsARingAndGrowsToNine) {
    TilePattern pattern;   // side 1, the centre ignore
    EXPECT_EQ(patternGridSide(pattern), 3);
    // the centre of the 3 x 3 grid is the pattern's only cell; the ring reads ignore
    ASSERT_TRUE(setPatternGridCell(pattern, 3, 1, 1, valueCell(1)));
    EXPECT_EQ(pattern.side, 1);
    EXPECT_EQ(pattern.cells[0], valueCell(1));
    EXPECT_EQ(patternGridCell(pattern, 3, 0, 0).kind, TilePatternKind::Ignore);
    EXPECT_EQ(patternGridCell(pattern, 3, 1, 1), valueCell(1));

    // a ring cell grows the pattern to 3 (north of the centre: row 0, column 1)
    ASSERT_TRUE(setPatternGridCell(pattern, 3, 0, 1, valueCell(2, true)));
    EXPECT_EQ(pattern.side, 3);
    EXPECT_EQ(pattern.at(0, 1), valueCell(2, true));
    EXPECT_EQ(pattern.at(1, 1), valueCell(1));
    EXPECT_EQ(patternGridSide(pattern), 5);
    // the 5 x 5 grid puts the pattern at its middle
    EXPECT_EQ(patternGridCell(pattern, 5, 1, 2), valueCell(2, true));
    EXPECT_EQ(patternGridCell(pattern, 5, 0, 0).kind, TilePatternKind::Ignore);

    // grown one ring at a time to 9, where the grid stops growing
    int side = 3;
    while (side < 9) {
        const int grid = patternGridSide(pattern);
        ASSERT_TRUE(setPatternGridCell(pattern, grid, 0, 0, valueCell(1)));
        side += 2;
        EXPECT_EQ(pattern.side, side);
    }
    EXPECT_EQ(patternGridSide(pattern), 9);
    EXPECT_FALSE(setPatternGridCell(pattern, 9, 9, 0, valueCell(1)));
    EXPECT_FALSE(setPatternGridCell(pattern, 4, 0, 0, valueCell(1)));

    // clearing the outer cells trims it back: the stored form has no all-ignore ring
    for (int ring = 0; ring < 3; ring++) {
        const int grid = patternGridSide(pattern);
        const int offset = (grid - pattern.side) / 2;
        ASSERT_TRUE(setPatternGridCell(pattern, grid, offset, offset, TilePatternCell()));
    }
    EXPECT_EQ(pattern.side, 3);
    ASSERT_TRUE(setPatternGridCell(pattern, 5, 1, 2, TilePatternCell()));
    EXPECT_EQ(pattern.side, 1);
    EXPECT_EQ(pattern.cells[0], valueCell(1));
}

TEST(TileRulesWindow, ClickCycleRequiresFlipsAndClears) {
    const PaletteChoice solid{PaletteChoice::Kind::Value, 1, {}};
    const TilePatternCell ignore;
    // first click: the value; second: not the value; third: the value again
    const TilePatternCell first = clickedPatternCell(ignore, solid, false);
    EXPECT_EQ(first, valueCell(1));
    const TilePatternCell second = clickedPatternCell(first, solid, false);
    EXPECT_EQ(second, valueCell(1, true));
    EXPECT_EQ(clickedPatternCell(second, solid, false), valueCell(1));
    // a cell holding another value takes the chosen one
    EXPECT_EQ(clickedPatternCell(valueCell(2, true), solid, false), valueCell(1));
    // right clears whatever it holds
    EXPECT_EQ(clickedPatternCell(second, solid, true), ignore);
    EXPECT_EQ(clickedPatternCell(first, solid, true), ignore);

    const PaletteChoice ground{PaletteChoice::Kind::Group, 0, "Ground"};
    const TilePatternCell group = clickedPatternCell(ignore, ground, false);
    EXPECT_EQ(group.kind, TilePatternKind::Group);
    EXPECT_EQ(group.group, "Ground");
    const TilePatternCell notGroup = clickedPatternCell(group, ground, false);
    EXPECT_EQ(notGroup.kind, TilePatternKind::NotGroup);
    EXPECT_EQ(notGroup.group, "Ground");

    // "not any" is empty, and the reverse
    const PaletteChoice any{PaletteChoice::Kind::Any, 0, {}};
    const TilePatternCell anyCell = clickedPatternCell(ignore, any, false);
    EXPECT_EQ(anyCell.kind, TilePatternKind::Any);
    EXPECT_EQ(clickedPatternCell(anyCell, any, false).kind, TilePatternKind::Empty);
    const PaletteChoice empty{PaletteChoice::Kind::Empty, 0, {}};
    const TilePatternCell emptyCell = clickedPatternCell(ignore, empty, false);
    EXPECT_EQ(emptyCell.kind, TilePatternKind::Empty);
    EXPECT_EQ(clickedPatternCell(emptyCell, empty, false).kind, TilePatternKind::Any);
}

TEST(TileRulesWindow, ThumbnailColoursAndTile) {
    const TileRulesData data = sampleRules();
    const TileRule* edge = data.findRule(1);
    ASSERT_NE(edge, nullptr);
    const std::vector<ThumbnailCell> cells = patternThumbnail(data, edge->pattern);
    ASSERT_EQ(cells.size(), 9u);
    // ". _ ." / ". Solid ." / ". . .": ignore is transparent, empty near black, Solid its colour
    EXPECT_EQ(cells[0].rgba[3], 0);
    EXPECT_EQ(cells[1].rgba[3], 255);
    EXPECT_LT(cells[1].rgba[0], 40);
    EXPECT_EQ(cells[4].rgba[0], 0x8a);
    EXPECT_EQ(cells[4].rgba[1], 0x6a);
    EXPECT_EQ(cells[4].rgba[2], 0x3f);
    EXPECT_FALSE(cells[4].negated);
    for (size_t i : {0u, 2u, 3u, 5u, 6u, 7u, 8u}) EXPECT_EQ(cells[i].rgba[3], 0) << i;

    // a group cell takes its first value's colour; a negated cell is marked
    TilePattern pattern;
    pattern.cells[0].kind = TilePatternKind::NotGroup;
    pattern.cells[0].group = "Ground";
    const std::vector<ThumbnailCell> group = patternThumbnail(data, pattern);
    ASSERT_EQ(group.size(), 1u);
    EXPECT_EQ(group[0].rgba[0], 0x8a);
    EXPECT_TRUE(group[0].negated);

    EXPECT_EQ(thumbnailTile(*edge), 5);
    TileRule stamped;
    TileRuleStamp stamp;
    stamp.width = 2;
    stamp.height = 1;
    stamp.tiles = {TileRef{20, {}}, TileRef{21, {}}};
    stamp.anchorX = 1;
    stamped.stamps.push_back(stamp);
    EXPECT_EQ(thumbnailTile(stamped), 21);
    EXPECT_EQ(thumbnailTile(TileRule()), NO_TILE);
}

TEST(TileRulesWindow, PastedRulesGetNewIdsAndSalts) {
    TileRulesData data = sampleRules();
    const RulesClipboard copied = copyRules(data, {2});
    ASSERT_EQ(copied.rules.size(), 1u);
    EXPECT_EQ(copied.valueNames.at(1), "Solid");
    EXPECT_EQ(copied.valueNames.at(2), "Water");   // its outside

    CountingSalts salts;
    std::vector<int> pasted;
    std::string error;
    // after rule 1 of group A: between rules 1 and 2
    ASSERT_TRUE(pasteClipboard(data, copied, 0, 0, 0, salts.source(), pasted, error)) << error;
    ASSERT_EQ(pasted.size(), 1u);
    EXPECT_EQ(pasted[0], 10);   // next_id
    EXPECT_EQ(data.nextId, 11);
    EXPECT_EQ(ruleIds(data.layers[0].groups[0]), (std::vector<int>{1, 10, 2}));
    const TileRule* copy = data.findRule(10);
    const TileRule* original = data.findRule(2);
    ASSERT_TRUE(copy && original);
    EXPECT_EQ(copy->salt, 1000u);
    EXPECT_EQ(original->salt, 22u);
    EXPECT_EQ(copy->pattern, original->pattern);
    EXPECT_EQ(copy->tiles, original->tiles);
    EXPECT_EQ(copy->outside, original->outside);

    // pasting again gives yet another id and salt: ids are never reused
    ASSERT_TRUE(pasteClipboard(data, copied, 0, 1, -1, salts.source(), pasted, error)) << error;
    EXPECT_EQ(pasted, (std::vector<int>{11}));
    EXPECT_EQ(ruleIds(data.layers[0].groups[1]), (std::vector<int>{3, 11}));
    EXPECT_EQ(data.findRule(11)->salt, 1001u);

    // a group: under a unique name, every rule new
    const RulesClipboard group = copyGroup(data, 0, 0);
    ASSERT_TRUE(group.isGroup);
    ASSERT_TRUE(pasteClipboard(data, group, 0, 0, -1, salts.source(), pasted, error)) << error;
    ASSERT_EQ(data.layers[0].groups.size(), 3u);
    EXPECT_EQ(data.layers[0].groups[1].name, "A_2");
    EXPECT_EQ(pasted, (std::vector<int>{12, 13, 14}));
    EXPECT_EQ(ruleIds(data.layers[0].groups[1]), pasted);
    std::set<uint32_t> seen;
    for (const TileRuleGroup& g : data.layers[0].groups) {
        for (const TileRule& rule : g.rules) EXPECT_TRUE(seen.insert(rule.salt).second) << "salt " << rule.salt << " of rule " << rule.id;
    }
    std::vector<TilesetProblem> problems;
    tilerules::validate(data, problems);
    EXPECT_TRUE(problems.empty()) << problems.front().message;
}

TEST(TileRulesWindow, PasteIntoAnotherAssetMapsValuesByName) {
    const TileRulesData source = sampleRules();
    const RulesClipboard copied = copyRules(source, {1, 2});
    TileRulesData other;
    std::vector<TilesetProblem> problems;
    ASSERT_TRUE(tilerules::parse(R"({"version": 1, "values": [{"value": 1, "name": "Water"}, {"value": 7, "name": "Solid"}],
        "layers": [{"name": "Main", "groups": [{"name": "G"}]}]})", other, problems));
    CountingSalts salts;
    std::vector<int> pasted;
    std::string error;
    ASSERT_TRUE(pasteClipboard(other, copied, 0, 0, -1, salts.source(), pasted, error)) << error;
    ASSERT_EQ(pasted.size(), 2u);
    const TileRule* edge = other.findRule(pasted[0]);
    ASSERT_NE(edge, nullptr);
    EXPECT_EQ(edge->pattern.at(1, 1), valueCell(7));   // Solid is 7 here
    EXPECT_EQ(other.findRule(pasted[1])->outside.value, 1);   // Water is 1 here

    // a name the asset lacks refuses the whole paste
    TileRulesData lacking;
    ASSERT_TRUE(tilerules::parse(R"({"version": 1, "values": [{"value": 1, "name": "Solid"}], "layers": [{"name": "Main", "groups": [{"name": "G"}]}]})",
                                 lacking, problems));
    const TileRulesData before = lacking;
    EXPECT_FALSE(pasteClipboard(lacking, copied, 0, 0, -1, salts.source(), pasted, error));
    EXPECT_NE(error.find("Water"), std::string::npos) << error;
    EXPECT_EQ(lacking, before);
    // no group to paste rules into
    EXPECT_FALSE(pasteClipboard(lacking, copyRules(source, {3}), 0, 5, -1, salts.source(), pasted, error));
    EXPECT_EQ(lacking, before);
}

TEST(TileRulesWindow, ReorderValuesGroupsAndRules) {
    TileRulesData data = sampleRules();
    ASSERT_TRUE(moveValue(data, 2, 0));
    EXPECT_EQ(data.values[0].name, "Sand");
    EXPECT_EQ(data.values[1].name, "Solid");
    EXPECT_FALSE(moveValue(data, 3, 0));

    ASSERT_TRUE(moveGroup(data, 0, 1, 0));
    EXPECT_EQ(data.layers[0].groups[0].name, "B");
    EXPECT_FALSE(moveGroup(data, 1, 0, 0));

    // rule 2 to the front of its group, then rule 1 into group B (now first) at its end
    ASSERT_TRUE(moveRule(data, 2, 1, 0));
    EXPECT_EQ(ruleIds(data.layers[0].groups[1]), (std::vector<int>{2, 1}));
    ASSERT_TRUE(moveRule(data, 1, 0, SIZE_MAX));
    EXPECT_EQ(ruleIds(data.layers[0].groups[0]), (std::vector<int>{3, 1}));
    EXPECT_EQ(ruleIds(data.layers[0].groups[1]), (std::vector<int>{2}));
    EXPECT_FALSE(moveRule(data, 99, 0, 0));
    EXPECT_FALSE(moveRule(data, 2, 7, 0));
    // the ids and salts stay: moving never re-rolls the art (O5)
    EXPECT_EQ(data.findRule(1)->salt, 11u);
}

TEST(TileRulesWindow, StampFromSheetIsBottomRowFirst) {
    // a 3 x 2 sheet, id = row * 10 + column, (2, 1) has no tile
    const auto tileAt = [](int column, int row) { return column == 2 && row == 1 ? NO_TILE : row * 10 + column; };
    const TileRuleStamp stamp = stampFromSheet(tileAt, 2, 1, 0, 0);   // dragged from the bottom-right
    EXPECT_EQ(stamp.width, 3);
    EXPECT_EQ(stamp.height, 2);
    ASSERT_EQ(stamp.tiles.size(), 6u);
    // stored row 0 is the sheet's bottom row (row 1)
    EXPECT_EQ(stamp.at(0, 0).id, 10);
    EXPECT_EQ(stamp.at(1, 0).id, 11);
    EXPECT_EQ(stamp.at(2, 0).id, NO_TILE);
    EXPECT_EQ(stamp.at(0, 1).id, 0);
    EXPECT_EQ(stamp.at(2, 1).id, 2);
    EXPECT_EQ(stamp.anchorX, 0);
    EXPECT_EQ(stamp.anchorY, 0);
}

TEST(TileRulesWindow, ProblemsPointAtTheirRuleAndOnlyNewBlockingOnesStopAWrite) {
    TileRulesData data = sampleRules();
    const ProblemPlace rule = problemPlace(data, "layers[0].groups[1].rules[0].pattern[0]");
    EXPECT_EQ(rule.layer, 0);
    EXPECT_EQ(rule.group, 1);
    EXPECT_EQ(rule.ruleId, 3);
    const ProblemPlace group = problemPlace(data, "layers[0].groups[0].name");
    EXPECT_EQ(group.group, 0);
    EXPECT_EQ(group.ruleId, -1);
    EXPECT_EQ(problemPlace(data, "values[1].name").value, 2);
    EXPECT_EQ(problemPlace(data, "layers[4].groups[0]").layer, -1);
    EXPECT_EQ(problemPlace(data, "next_id").layer, -1);

    // a rule still without tiles is listed but does not stop an edit; a duplicate name does
    std::vector<TilesetProblem> before;
    tilerules::validate(data, before);
    ASSERT_TRUE(before.empty());
    TileRulesData noTiles = data;
    noTiles.addRule(0, 0, 5);
    std::vector<TilesetProblem> after;
    tilerules::validate(noTiles, after);
    ASSERT_FALSE(after.empty());
    EXPECT_EQ(after.front().kind, "no_tiles");
    EXPECT_EQ(newBlockingProblem(before, after), nullptr);
    TileRulesData duplicate = data;
    duplicate.values[1].name = "Solid";
    after.clear();
    tilerules::validate(duplicate, after);
    const TilesetProblem* blocking = newBlockingProblem(before, after);
    ASSERT_NE(blocking, nullptr);
    EXPECT_EQ(blocking->kind, "duplicate_name");
    // a problem the file already had does not stop other edits, even when a reorder moves its path
    std::vector<TilesetProblem> moved;
    TileRulesData reordered = duplicate;
    moveValue(reordered, 0, 2);
    tilerules::validate(reordered, moved);
    EXPECT_EQ(newBlockingProblem(after, moved), nullptr);
}

TEST(TileRulesWindow, DeletePromptSaysTheCountsAndThePreviewPicksItsValue) {
    TileRulesUseCount use;
    use.rules = 2;
    use.cells = 120;
    const std::string value = deleteMessage(TileRulesUse::Kind::Value, "Solid", use);
    EXPECT_NE(value.find("\"Solid\""), std::string::npos) << value;
    EXPECT_NE(value.find("2 rules"), std::string::npos) << value;
    EXPECT_NE(value.find("120 cells"), std::string::npos) << value;
    use.rules = 1;
    use.cells = 1;
    const std::string group = deleteMessage(TileRulesUse::Kind::Group, "Plants", use);
    EXPECT_NE(group.find("1 rule "), std::string::npos) << group;
    EXPECT_NE(group.find("1 cell "), std::string::npos) << group;
    EXPECT_NE(deleteMessage(TileRulesUse::Kind::RuleLayer, "Walls", use).find("\"Walls\""), std::string::npos);

    // the counts the prompt shows: rulesUsing counts patterns and outsides naming the value
    const TileRulesData data = sampleRules();
    EXPECT_EQ(rulesUsing(data, TileRulesUse{TileRulesUse::Kind::Value, 2, {}, {}}), 1u);   // rule 2's outside
    EXPECT_EQ(rulesUsing(data, TileRulesUse{TileRulesUse::Kind::Value, 1, {}, {}}), 2u);

    EXPECT_EQ(previewSampleValue(data, 0, 2), 2);
    EXPECT_EQ(previewSampleValue(data, 0, 0), 1);    // rule 1's centre
    EXPECT_EQ(previewSampleValue(data, 0, 99), 1);
    EXPECT_EQ(previewSampleValue(TileRulesData(), 0, 0), 0);
}

TEST(TileRulesWindow, NamesStayUniqueIdentifiers) {
    const std::set<std::string> taken = {"Group", "Group_2"};
    EXPECT_EQ(uniqueName("Group", [&](const std::string& n) { return taken.count(n) > 0; }), "Group_3");
    EXPECT_EQ(uniqueName("Plants", [&](const std::string& n) { return taken.count(n) > 0; }), "Plants");
    EXPECT_EQ(identifierFrom("Deep Water"), "Deep_Water");
    EXPECT_EQ(identifierFrom("2nd"), "_2nd");
    EXPECT_EQ(identifierFrom("empty"), "empty_");
    EXPECT_EQ(identifierFrom(""), "Value");
    EXPECT_TRUE(tilerules::isIdentifier(identifierFrom("a-b c")));
}

// R108: values and Levels take colours from one palette, levels::leastUsedColor's
TEST(TileRulesWindow, NewValuesTakeTheLevelPalettesLeastUsedColour) {
    const auto hex = [](const Vector4& c) {
        char text[8];
        std::snprintf(text, sizeof(text), "#%02x%02x%02x", (unsigned)std::lround(c.x * 255.0f), (unsigned)std::lround(c.y * 255.0f),
                      (unsigned)std::lround(c.z * 255.0f));
        return std::string(text);
    };
    EXPECT_EQ(newValueColor(TileRulesData()), hex(levels::paletteColor(0)));
    EXPECT_EQ(newTileRules("Cave", AssetRef()).values[0].color, hex(levels::paletteColor(0)));
    EXPECT_EQ(leastUsedColor({hex(levels::paletteColor(0)), hex(levels::paletteColor(1)), hex(levels::paletteColor(0))}), hex(levels::paletteColor(2)));
    // every palette colour taken once and the first twice: the second; case and colours off the palette do not matter
    std::vector<std::string> used;
    for (size_t i = 0; i < levels::PALETTE_SIZE; i++) used.push_back(hex(levels::paletteColor(i)));
    used.push_back(hex(levels::paletteColor(0)));
    for (char& c : used.back()) c = (char)std::toupper((unsigned char)c);
    used.push_back("#123456");
    EXPECT_EQ(leastUsedColor(used), hex(levels::paletteColor(1)));
    // the colour a value took reads back as that palette entry where Levels count colours
    std::vector<Vector4> levelColours;
    for (size_t i = 0; i < 3; i++) {
        const std::string text = hex(levels::paletteColor(i));
        levelColours.push_back(Vector4(std::stoi(text.substr(1, 2), nullptr, 16) / 255.0f, std::stoi(text.substr(3, 2), nullptr, 16) / 255.0f,
                                       std::stoi(text.substr(5, 2), nullptr, 16) / 255.0f, 1.0f));
    }
    EXPECT_EQ(levels::leastUsedColor(levelColours), levels::paletteColor(3));
}

TEST(TileRulesWindow, RuleIdsByOrderAreTheSolversOrders) {
    TileRulesData data = sampleRules();
    // an optional group, a disabled rule and a disabled group shift the orders
    data.layers[0].groups[1].optional = true;
    data.findRule(1)->enabled = false;
    EXPECT_EQ(ruleIdsByOrder(data, 0, {}), (std::vector<int>{2}));
    EXPECT_EQ(ruleIdsByOrder(data, 0, {"B"}), (std::vector<int>{2, 3}));
    data.layers[0].groups[0].enabled = false;
    EXPECT_EQ(ruleIdsByOrder(data, 0, {"B"}), (std::vector<int>{3}));
    EXPECT_TRUE(ruleIdsByOrder(data, 4, {}).empty());

    // what the solver writes: each entry's order names the rule explain says made it
    TileRulesData solved = sampleRules();
    TilesetData sheet;
    sheet.tileWidth = sheet.tileHeight = 16;
    TilesetSource source;
    sheet.sources.push_back(source);
    for (int i = 0; i < 10; i++) sheet.addTile(0, i, 0);
    TileCells values;
    for (int x = 0; x < 4; x++) values.setTerrainValue(CellCoord{x, 0}, 1);
    values.setTerrainValue(CellCoord{6, 0}, 3);
    const std::vector<std::string> enabled;
    tilerules::SolveContext ctx{solved, 0, sheet};
    std::vector<TileCellEntry> entries;
    ASSERT_TRUE(tilerules::solveEntries(values, ctx, CellRect{0, 0, 6, 1}, entries));
    ASSERT_FALSE(entries.empty());
    const std::vector<int> ids = ruleIdsByOrder(solved, 0, enabled);
    for (const TileCellEntry& item : entries) {
        const tilerules::Explanation why = tilerules::explain(values, ctx, item.cell);
        ASSERT_FALSE(why.rules.empty());
        ASSERT_LT(item.entry.order, ids.size());
        EXPECT_EQ(ids[item.entry.order], why.rules.front().ruleId) << item.cell.x << "," << item.cell.y;
    }
}

TEST(TileRulesWindow, SceneCellsUsingCountsValuesGroupsAndRuleLayers) {
    const std::string rulesPath = "rwin-scene-cells.tilerules";
    const std::string tilesetPath = "rwin-scene-cells.tileset";
    TileRulesPool::set(rulesPath, std::make_shared<TileRulesData>(sampleRules()));
    auto sheet = std::make_shared<TilesetData>();
    sheet->tileWidth = sheet->tileHeight = 16;
    sheet->sources.push_back(TilesetSource());
    for (int i = 0; i < 10; i++) sheet->addTile(0, i, 0);
    TilesetPool::set(tilesetPath, sheet);

    auto scene = std::make_unique<Scene>();
    const auto under = [&](Entity parent) {
        const Entity entity = scene->createEntity();
        scene->addComponent<Transform>(entity, Transform());
        if (parent != NULL_ENTITY) scene->addEntityChild(parent, entity, false);
        return entity;
    };
    const Entity grid = under(NULL_ENTITY);
    GridComponent cells;
    cells.cellSize = Vector2(16.0f, 16.0f);
    scene->addComponent<GridComponent>(grid, cells);
    // Solid x4 (the edge rule of group A on each), Sand (#Ground: group B), Water (no rule)
    const Entity logic = under(grid);
    TilemapLayerComponent values;
    values.tileRules = AssetRef(rulesPath);
    values.chunkSize = 8;
    for (int x = 0; x < 4; x++) values.cells.edit().setTerrainValue(CellCoord{x, 0}, 1);
    values.cells.edit().setTerrainValue(CellCoord{5, 0}, 3);
    values.cells.edit().setTerrainValue(CellCoord{7, 0}, 2);
    scene->addComponent<TilemapLayerComponent>(logic, values);
    const Entity walls = under(grid);
    TilemapLayerComponent art;
    art.tileset = AssetRef(tilesetPath);
    art.tileRules = AssetRef(rulesPath);
    art.ruleLayer = "Walls";
    art.valueSource = logic;
    art.chunkSize = 8;
    scene->addComponent<TilemapLayerComponent>(walls, art);
    // a layer of another asset counts for nothing
    const Entity other = under(grid);
    TilemapLayerComponent stranger;
    stranger.tileRules = AssetRef("rwin-other.tilerules");
    stranger.chunkSize = 8;
    stranger.cells.edit().setTerrainValue(CellCoord{0, 3}, 1);
    scene->addComponent<TilemapLayerComponent>(other, stranger);

    std::shared_ptr<TilemapSystem> tilemaps = scene->getSystem<TilemapSystem>();
    ASSERT_TRUE(tilemaps);
    tilemaps->setEditMode(true);
    for (int frame = 0; frame < 60; frame++) {
        tilemaps->update(1.0 / 60.0);
        if (frame > 2 && !tilemaps->isSolving(scene->getComponent<TilemapLayerComponent>(walls))) break;
    }
    ASSERT_EQ(scene->getComponent<TilemapLayerComponent>(walls).generatedTiles, 5u) << "the Rule layer solved";

    const TileRulesData data = sampleRules();
    const std::string asset = TileRulesPool::pathOf(AssetRef(rulesPath));
    const auto cellsOf = [&](TileRulesUse use) { return sceneCellsUsing(scene.get(), asset, data, use); };
    EXPECT_EQ(cellsOf(TileRulesUse{TileRulesUse::Kind::Value, 1, {}, {}}), 4u);
    EXPECT_EQ(cellsOf(TileRulesUse{TileRulesUse::Kind::Value, 3, {}, {}}), 1u);
    EXPECT_EQ(cellsOf(TileRulesUse{TileRulesUse::Kind::Value, 2, {}, {}}), 1u);
    EXPECT_EQ(cellsOf(TileRulesUse{TileRulesUse::Kind::Group, 0, "Walls", "A"}), 4u);
    EXPECT_EQ(cellsOf(TileRulesUse{TileRulesUse::Kind::Group, 0, "Walls", "B"}), 1u);
    EXPECT_EQ(cellsOf(TileRulesUse{TileRulesUse::Kind::RuleLayer, 0, "Walls", {}}), 5u);
    EXPECT_EQ(cellsOf(TileRulesUse{TileRulesUse::Kind::RuleLayer, 0, "Shadows", {}}), 0u);
    EXPECT_EQ(sceneCellsUsing(scene.get(), "elsewhere.tilerules", data, TileRulesUse{TileRulesUse::Kind::Value, 1, {}, {}}), 0u);

    scene.reset();
    TileRulesPool::invalidate(rulesPath);
    TilesetPool::invalidate(tilesetPath);
}

namespace {

    // An open scene under R86's asset (blob_47 plus a fill, 48 rules) over a 256 x 256 Values layer
    // of noise, its Rule layer solved in Edit mode: what the window's edits and the value brushes
    // cost the scene they show in
    class TileRulesLive : public ::testing::Test {
    protected:
        const std::string rulesPath = "rwin-live.tilerules";
        const std::string tilesetPath = "rwin-live.tileset";
        TileRulesData rules;
        std::unique_ptr<Scene> scene;
        std::shared_ptr<TilemapSystem> tilemaps;
        Entity logic = NULL_ENTITY;
        Entity walls = NULL_ENTITY;

        void SetUp() override {
            auto sheet = std::make_shared<TilesetData>();
            sheet->tileWidth = sheet->tileHeight = 16;
            sheet->sources.push_back(TilesetSource());
            for (int row = 0; row < 11; row++) {
                for (int column = 0; column < 12; column++) sheet->addTile(0, column, row);
            }
            TilesetPool::set(tilesetPath, sheet);
            std::vector<TilesetProblem> problems;
            ASSERT_TRUE(tilerules::parse(R"({"version": 1, "values": [{"value": 1, "name": "V"}], "layers": [{"name": "Walls"}]})", rules, problems));
            RuleTemplateOptions blob;
            blob.kind = RuleTemplate::Blob47;
            blob.value = 1;
            uint32_t salt = 1;
            ASSERT_TRUE(applyRuleTemplate(rules, 0, "Ground", *sheet, blob, [&salt]() { return salt++; }, problems))
                << (problems.empty() ? std::string() : problems.front().message);
            TileRule* fill = rules.addRule(0, 0, salt++);
            fill->pattern.cells[0] = valueCell(1);
            fill->tiles.push_back(TileRuleTile{TileRef{100, ""}, 1.0f});
            ASSERT_EQ(rules.layers[0].groups[0].rules.size(), 48u);
            TileRulesPool::set(rulesPath, std::make_shared<TileRulesData>(rules));

            scene = std::make_unique<Scene>();
            const auto under = [&](Entity parent) {
                const Entity entity = scene->createEntity();
                scene->addComponent<Transform>(entity, Transform());
                if (parent != NULL_ENTITY) scene->addEntityChild(parent, entity, false);
                return entity;
            };
            const Entity grid = under(NULL_ENTITY);
            GridComponent cells;
            cells.cellSize = Vector2(16.0f, 16.0f);
            scene->addComponent<GridComponent>(grid, cells);
            logic = under(grid);
            TilemapLayerComponent values;
            values.tileRules = AssetRef(rulesPath);
            for (int y = 0; y < 256; y++) {
                for (int x = 0; x < 256; x++) {
                    if (tilerules::valueNoise(1, 8, 2, x, y) < 32768) values.cells.edit().setTerrainValue(CellCoord{x, y}, 1);
                }
            }
            scene->addComponent<TilemapLayerComponent>(logic, values);
            walls = under(grid);
            TilemapLayerComponent art;
            art.tileset = AssetRef(tilesetPath);
            art.tileRules = AssetRef(rulesPath);
            art.ruleLayer = "Walls";
            art.valueSource = logic;
            scene->addComponent<TilemapLayerComponent>(walls, art);

            tilemaps = scene->getSystem<TilemapSystem>();
            ASSERT_TRUE(tilemaps);
            tilemaps->setEditMode(true);
            ASSERT_GT(settle(2), 0);
            ASSERT_GT(drawn().generatedTiles, 20000u) << "the first solve";
        }

        void TearDown() override {
            tilemaps.reset();
            scene.reset();
            TileRulesPool::invalidate(rulesPath);
            TilesetPool::invalidate(tilesetPath);
        }

        const TilemapLayerComponent& drawn() const { return scene->getComponent<TilemapLayerComponent>(walls); }
        TilemapLayerComponent& valuesLayer() { return scene->getComponent<TilemapLayerComponent>(logic); }

        // the frames until the Rule layer is solved (an Edit-mode full solve is cut in 4 ms slices,
        // one a frame, nearest the camera first), at least `least`; 0 when it never is
        int settle(int least) {
            for (int frame = 1; frame < 100000; frame++) {
                tilemaps->update(1.0 / 60.0);
                if (frame >= least && !tilemaps->isSolving(drawn())) return frame;
            }
            return 0;
        }

        // a cell inside a solid region (all eight neighbours solid): one rule draws it
        CellCoord innerCell() {
            const TileCells& read = valuesLayer().cells.read();
            for (int y = 1; y < 255; y++) {
                for (int x = 1; x < 255; x++) {
                    bool solid = true;
                    for (int dy = -1; dy <= 1 && solid; dy++)
                        for (int dx = -1; dx <= 1 && solid; dx++) solid = read.getTerrainValue(CellCoord{x + dx, y + dy}) == 1;
                    if (solid) return CellCoord{x, y};
                }
            }
            return CellCoord{-1, -1};
        }
    };

}

// R106: an edit in the window re-solves the open scenes within 100 ms. What a write does to each
// open scene (writeTileRulesFile -> TileRulesPool::set, then refreshTileRules ->
// TilemapSystem::refreshRules), timed until the scene's Rule layer shows the edit: the frames' work
// back to back, or the frames at 60 fps when that is longer
TEST_F(TileRulesLive, AnEditReSolvesTheOpenSceneWithinTheBudget) {
    const CellCoord inner = innerCell();
    ASSERT_GE(inner.x, 0);
    // the edit: the rule drawing that cell draws another tile (one the template leaves unused), timed
    // three times (the best kept)
    TilemapLayer layer(scene.get(), walls);
    ASSERT_FALSE(layer.getGeneratedTiles(inner.x, inner.y).empty());
    int32_t previous = cellValueTile(layer.getGeneratedTiles(inner.x, inner.y).front().value);
    using Clock = std::chrono::steady_clock;
    double best = 1e30;
    int frames = 0;
    const uint64_t solvesBefore = drawn().ruleSolves;
    for (int round = 0; round < 3; round++) {
        const int32_t tile = 120 + round;
        for (TileRule& rule : rules.layers[0].groups[0].rules) {
            for (TileRuleTile& alternative : rule.tiles) {
                if (alternative.tile.id == previous) alternative.tile.id = tile;
            }
        }
        previous = tile;
        auto edited = std::make_shared<TileRulesData>(rules);
        const Clock::time_point start = Clock::now();
        TileRulesPool::set(rulesPath, edited);
        tilemaps->refreshRules(TileRulesPool::pathOf(AssetRef(rulesPath)));
        const int took = settle(1);
        ASSERT_GT(took, 0);
        // the editor draws a frame at most every 1/60 s: the slices alone take that long a frame
        const double ms = std::max(std::chrono::duration<double, std::milli>(Clock::now() - start).count(), took * 1000.0 / 60.0);
        if (ms < best) {
            best = ms;
            frames = took;
        }
        const std::vector<TileEntry> shown = layer.getGeneratedTiles(inner.x, inner.y);
        ASSERT_FALSE(shown.empty());
        EXPECT_EQ(cellValueTile(shown.front().value), tile) << "the open scene shows the edit";
    }
    EXPECT_GT(drawn().ruleSolves, solvesBefore);
    std::printf("[bench] tile rules window: an edit of R86's asset (48 rules, 256 x 256 values) re-solved in the open scene in %d frames, "
                "%.2f ms at 60 fps (budget 100 ms)\n", frames, best);
    const double slack = jasperengine::editor::test::perfSlack();
    if (slack > 0.0) {
        EXPECT_LT(best, 100.0 * slack);
    }
}

// R92: a stroke's value-and-rules preview stays under 1 ms per pointer event on R86's asset: each
// event the value brush writes the cell under the pointer (TilemapSceneTool's Paint through
// writeValueCells into the stroke's patch) and the frame re-solves the cells it affects
TEST_F(TileRulesLive, AStrokesPreviewPerPointerEventWithinTheBudget) {
    const TileGridSpec spec{};
    TilemapLayer layer(scene.get(), walls);
    using Clock = std::chrono::steady_clock;
    constexpr int events = 200;
    double best = 1e30;
    for (int round = 0; round < 3; round++) {
        TileCells& cells = valuesLayer().cells.edit();
        const ValueTarget target{cells, spec, TileLayerBounds()};
        BrushEdit edit;
        const int row = 40 + round * 50;
        // a stroke along a row, one cell an event, each flipping its cell (so every event changes one)
        std::vector<int> flipped;
        for (int i = 0; i < events; i++) flipped.push_back(cells.getTerrainValue(CellCoord{20 + i, row}) == 1 ? 0 : 1);
        const uint64_t solves = drawn().ruleSolves;
        const Clock::time_point start = Clock::now();
        for (int i = 0; i < events; i++) {
            const std::vector<CellCoord> under{CellCoord{20 + i, row}};
            ASSERT_TRUE(writeValueCells(target, under, flipped[(size_t)i], edit));
            tilemaps->update(1.0 / 60.0);
        }
        best = std::min(best, std::chrono::duration<double, std::micro>(Clock::now() - start).count() / events);
        EXPECT_EQ(drawn().ruleSolves, solves + events) << "each event's cells solved in its own frame";
        const int middle = events / 2;
        EXPECT_EQ(layer.getGeneratedTiles(20 + middle, row).empty(), flipped[(size_t)middle] == 0) << "the preview shows the stroke";
    }
    std::printf("[bench] value brush on R86's asset (48 rules, 256 x 256 values): %.1f us per pointer event, the write and its re-solve (budget 1000 us)\n",
                best);
    const double slack = jasperengine::editor::test::perfSlack();
    if (slack > 0.0) {
        EXPECT_LT(best, 1000.0 * slack);
    }
}

}  // namespace TileRulesWindowTest_cpp
