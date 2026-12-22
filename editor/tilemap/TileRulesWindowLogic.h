// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

// What the Tile Rules window (docs/specs/S106-level-design.md R105, R107, R109, O5) does to a
// TileRulesData, apart from drawing it: the pattern grid's editing (a ring of ignore cells around
// the pattern so it can grow to 9 x 9, stored trimmed), the click cycle of a pattern cell, the
// thumbnail of a rule, reordering, the clipboard of rules and groups, stamps cut from a tile
// sheet, the validation strip's places and the delete prompt. Pure, so it is tested below the UI
// (editor/tests/tilemap/TileRulesWindowTest.cpp).

#pragma once

#include "tilemap/TileRuleTemplates.h"
#include "tilemap/TileRules.h"
#include "tilemap/TileRulesEdit.h"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <string>
#include <vector>

namespace jasperengine::editor::tilemap::ruleswindow {

    // ---- the pattern grid
    // The side the grid shows: the pattern with one ring of ignore cells around it, at most 9
    int patternGridSide(const TilePattern& pattern);
    // the cell of the grid (row 0 the top) as the pattern holds it; the ring outside it is ignore
    TilePatternCell patternGridCell(const TilePattern& pattern, int gridSide, int row, int column);
    // Sets a cell of the grid: the pattern grows to the grid's side, takes the cell, then is trimmed
    // of all-ignore outer rings (the stored form, R14). False when the cell is outside the grid.
    bool setPatternGridCell(TilePattern& pattern, int gridSide, int row, int column, const TilePatternCell& cell);

    // What a click on the grid puts in a cell: the palette's choice
    struct PaletteChoice {
        enum class Kind : uint8_t { Value, Group, Any, Empty };
        Kind kind = Kind::Value;
        int value = 0;                   // Value: its number
        std::string group;               // Group: its name
        bool operator==(const PaletteChoice& o) const { return kind == o.kind && value == o.value && group == o.group; }
    };
    // the pattern cell that requires the choice (Value, Group, Any, Empty)
    TilePatternCell requirementOf(const PaletteChoice& choice);
    // R105's click cycle: a right click clears the cell (ignore); a left click sets the choice's
    // requirement, and a left click on a cell that already holds it flips it to "not" (Value to
    // NotValue, Group to NotGroup, Any to Empty, the reverse on the next click)
    TilePatternCell clickedPatternCell(const TilePatternCell& current, const PaletteChoice& choice, bool rightButton);

    // ---- thumbnails
    struct ThumbnailCell {
        uint8_t rgba[4] = {0, 0, 0, 0};  // the cell's colour; alpha 0: ignore
        bool negated = false;            // NotValue, NotGroup: drawn crossed out
    };
    // the pattern as coloured cells, row-major, top row first: a value in its colour, a group in its
    // colour (else the colour of its first value), any light grey, empty near black
    std::vector<ThumbnailCell> patternThumbnail(const TileRulesData& data, const TilePattern& pattern);
    // the tile a rule's thumbnail shows: its first alternative, else its first stamp's anchor tile
    // (else that stamp's first tile); NO_TILE when it has none
    int32_t thumbnailTile(const TileRule& rule);
    // "#rrggbb" -> rgb; false (rgb untouched) when it is not one
    bool parseHexColor(const std::string& text, uint8_t rgb[3]);

    // ---- reordering (each false when an index or id does not exist; data untouched then)
    bool moveValue(TileRulesData& data, size_t from, size_t to);
    bool moveGroup(TileRulesData& data, int layer, size_t from, size_t to);
    // moves the rule to group `toGroup` of its rule layer, at `toIndex` among that group's rules as
    // they are without it (clamped to its end)
    bool moveRule(TileRulesData& data, int ruleId, int toGroup, size_t toIndex);

    // ---- the clipboard (O5: what is pasted gets new ids from next_id and new salts)
    struct RulesClipboard {
        bool isGroup = false;
        TileRuleGroup group;             // isGroup: the group with its rules
        std::vector<TileRule> rules;     // otherwise the rules
        // the numbers the copied patterns and outsides name, by name: a paste into another asset maps
        // them to its values of the same names
        std::map<int, std::string> valueNames;
        bool empty() const { return !isGroup && rules.empty(); }
    };
    // the rules with these ids, in the asset's order (unknown ids are skipped)
    RulesClipboard copyRules(const TileRulesData& data, const std::vector<int>& ids);
    RulesClipboard copyGroup(const TileRulesData& data, int layer, int group);
    // Pastes: a group goes after group `group` of `layer` (-1: first) under a unique name; rules go
    // into group `group` after its rule `afterIndex` (-1: at its end). Every pasted rule takes the
    // next id (TileRulesData::addRule, so ids are never reused) and a salt from `salt`; values are
    // mapped by name. All or nothing: false with `error` (no such layer or group, a value name the
    // asset lacks) leaves `data` unchanged. `pasted` gets the new rules' ids in order.
    bool pasteClipboard(TileRulesData& data, const RulesClipboard& clipboard, int layer, int group, int afterIndex, const SaltSource& salt,
                        std::vector<int>& pasted, std::string& error);

    // ---- names
    // `base` when free, else base_2, base_3, ... (identifiers, R1)
    std::string uniqueName(const std::string& base, const std::function<bool(const std::string&)>& taken);
    // a name made an identifier: other characters become _, a leading digit gets a _ before it,
    // a reserved word (extend, empty, fail) gets a _ after it; "" gives "Value"
    std::string identifierFrom(const std::string& text);

    // ---- the validation strip
    // Where a problem's JSON path ("layers[0].groups[1].rules[2].pattern[0]") points: its rule
    // layer, group and rule id, or the value (values[i]); -1 / 0 for what it does not name
    struct ProblemPlace {
        int layer = -1;
        int group = -1;
        int ruleId = -1;
        int value = 0;
    };
    ProblemPlace problemPlace(const TileRulesData& data, const std::string& field);
    // A problem that makes the document wrong to write (a duplicate or invalid name, id or number,
    // a pattern or value out of range, an unknown value); rules still without tiles, a tile the
    // tileset lacks and a group no value belongs to yet are listed but do not stop an edit
    bool blocksWrite(const TilesetProblem& problem);
    // the first blocking problem of `after` that `before` did not have (an edit that adds it is
    // refused); null when none
    const TilesetProblem* newBlockingProblem(const std::vector<TilesetProblem>& before, const std::vector<TilesetProblem>& after);

    // ---- stamps
    // The stamp a rectangle of a tile sheet gives (columns col0..col1, rows row0..row1, rows down
    // the sheet as the grid draws them, in any order): its tiles bottom row first as TileRuleStamp
    // stores them, a sheet cell without a tile a hole; the anchor its bottom-left cell
    TileRuleStamp stampFromSheet(const std::function<int32_t(int column, int row)>& tileAt, int col0, int row0, int col1, int row1);

    // ---- R107
    // what the delete prompt of a used value, group or rule layer named `name` says: its counts
    std::string deleteMessage(TileRulesUse::Kind kind, const std::string& name, const TileRulesUseCount& use);

    // ---- R110: which rule made a generated tile
    // The rule ids of a rule layer by the `order` its entries carry (index = order): the enabled
    // rules of its enabled groups, an optional group only when `enabledGroups` lists it, in list
    // order, as tilerules::compile numbers them
    std::vector<int> ruleIdsByOrder(const TileRulesData& data, int layer, const std::vector<std::string>& enabledGroups);

    // ---- the preview
    // The value the preview's sample is drawn in: `preferred` when the table has it, else the first
    // value a rule of the layer requires at its centre, else the table's first value (as
    // edit_tile_rules' preview chooses); 0 without values
    int previewSampleValue(const TileRulesData& data, int layer, int preferred);

}
