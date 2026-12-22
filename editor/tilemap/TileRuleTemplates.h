// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

// Tile Rules made from a tile sheet (docs/specs/S106-level-design.md R29, R30, R31, §6.6, O5): pure
// functions over a TileRulesData and the TilesetData its rule layer draws with. The Tile Rules
// window, edit_tile_rules and the one-drop tilemap creation call the same code.
//
// Templates (R29, §6.6) write one group from a block of tiles whose top-left tile is the origin:
//   blob_47, blob_47_godot and sides_16 take S50's sheet layouts (engine/core/tilemap/TerrainTemplates,
//     read through terrain::applyTemplate on a scratch copy of the tileset, so the layout tables live
//     in one place). Each distinct mask is one 3x3 rule: a side the piece expects to hold the main
//     value tests the value, one it expects not to hold it tests "not the value" (the outer value when
//     one is given); a blob corner is tested only between two sides that hold the value (S50 R24's
//     corner filter). A mask several tiles show (blob_47's isolated piece) is one rule whose tiles are
//     its alternatives.
//   block_3x3 reads nine tiles (top row north-west, north, north-east; then west, centre, east; then
//     south-west, south, south-east): the four corners (two adjacent sides not the value), the four
//     edges (one side not the value), the centre.
// Piece names are fixed strings: blob_<cr31 mask> for both blob layouts (so switching between them
// keeps the rules), sides_<i> (N=1 E=2 S=4 W=8), corner_ne / corner_nw / corner_se / corner_sw,
// edge_e / edge_n / edge_s / edge_w for block_3x3, and "full" for the piece with every neighbour
// (blob 255, sides 15, the block's centre). Rules are ordered by the number of constrained pattern
// cells, most first, then by piece name; "full" is last.
//
// Regeneration (R29, O5): applying a template to a group a template made keeps, for every piece that
// still exists, the rule's id, its salt and the tile alternatives the old template did not give it
// (added by hand), so the art of those rules does not re-roll. Rules of removed pieces go (their ids
// stay retired); rules without a piece (added by hand to the group) stay, after the template's.
//
// Salts (R19): every new rule takes its salt from the caller's SaltSource (randomSalt() in the
// editor; edit_tile_rules derives them from its call so a preview and its write agree), never from
// its id or its position.

#pragma once

#include "tilemap/TileRules.h"
#include "tilemap/Tileset.h"

#include <cstdint>
#include <functional>
#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace jasperengine::editor::tilemap {

    enum class RuleTemplate : uint8_t { Blob47, Blob47Godot, Sides16, Block3x3 };

    // "blob_47", "blob_47_godot", "sides_16", "block_3x3"
    const char* ruleTemplateName(RuleTemplate value);
    bool parseRuleTemplate(std::string_view text, RuleTemplate& out);
    // the block's size in tiles
    void ruleTemplateSize(RuleTemplate value, int& columns, int& rows);

    // a new rule's salt
    using SaltSource = std::function<uint32_t()>;

    struct RuleTemplateOptions {
        RuleTemplate kind = RuleTemplate::Block3x3;
        int32_t originTile = 0;          // the block's top-left tile
        int value = 0;                   // the main value's number
        int outer = 0;                   // the outer value's number; 0: "not the value"
    };

    // One piece of a template as it would become a rule (no id or salt), in the template's order.
    struct RuleTemplatePiece {
        std::string name;
        TilePattern pattern;
        std::vector<int32_t> tiles;      // the alternatives, in id order
    };
    // The pieces of a template over a tileset; false with problems (unknown_tile: a tile of the block
    // is missing; invalid_peering: hexagon tiles)
    bool ruleTemplatePieces(const TilesetData& tileset, const RuleTemplateOptions& options, std::vector<RuleTemplatePiece>& out,
                            std::vector<TilesetProblem>& problems);

    // The first tile (lowest id) at a sheet position [column, row] (the template's stored origin);
    // NO_TILE when none
    int32_t tileAtSheet(const TilesetData& tileset, int column, int row);

    // Writes or regenerates group `group` of rule layer `layer` from a template (see above). A group of
    // that name that no template made is refused (duplicate_name), as are an unknown layer
    // (unknown_rule_layer) or value (unknown_value). All or nothing: on false `data` is unchanged.
    bool applyRuleTemplate(TileRulesData& data, int layer, const std::string& group, const TilesetData& tileset, const RuleTemplateOptions& options,
                           const SaltSource& salt, std::vector<TilesetProblem>& problems);

    // R30: a blob or sides terrain set as a new group: one 3x3 rule per distinct peering, its tiles
    // the alternatives weighted by their probability; the centre is the value of the tile's terrain,
    // a side or (blob, between two own sides) corner seeing a terrain tests that terrain's value, one
    // seeing none tests "not the centre's value", "any" is ignored. Ordered most constrained first,
    // then by the count of positive tests, then by the first tile's id. `valueOfTerrain` gives the
    // value number of each of the set's terrains. A dual-grid set or hexagon tiles are refused
    // (invalid_peering); the terrain set is not touched. All or nothing.
    bool groupFromTerrainSet(TileRulesData& data, int layer, const std::string& group, const TilesetData& tileset, int set,
                             const std::vector<int>& valueOfTerrain, const SaltSource& salt, std::vector<TilesetProblem>& problems);

    // R31: duplicates group `group` of rule layer `layer` (or, with `group` empty, the whole rule
    // layer) as `name`, with every value token, outside value and template value mapped by `values`
    // (number -> number) and every tile moved by (shiftX, shiftY) columns and rows in its source sheet
    // (shiftY down the image, as sheet rows are). The copies get new ids and salts. A shifted tile
    // the tileset lacks fails the whole edit (missing_tile, naming the rule and the tile) before
    // anything changes.
    struct RuleRemapOptions {
        int layer = 0;
        std::string group;               // "" : the whole rule layer
        std::string name;                // the copy's name (unique among the groups of the layer, or the layers)
        std::map<int, int> values;
        int shiftX = 0;
        int shiftY = 0;
    };
    bool duplicateAndRemap(TileRulesData& data, const TilesetData& tileset, const RuleRemapOptions& options, const SaltSource& salt,
                           std::vector<TilesetProblem>& problems);

}
