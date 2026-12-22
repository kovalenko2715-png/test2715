// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

#ifndef TILEMAP_TILE_RULES_H
#define TILEMAP_TILE_RULES_H

// The Tile Rules asset (docs/specs/S106-level-design.md R1, R10-R15, R18, R20, R21, R32, R139,
// §6.2): a .tilerules JSON document (version 1; its GUID is in the .meta sidecar, S04) holding a
// value table and one or more rule layers. Parsed, written and validated here for the runtime,
// the cook step and the editor alike. Pure: no file access except saveFile (AtomicFile), no
// tileset loading (TileRulesPool resolves tile names against the layers' tilesets).
//
// Values (R1): numbers 1 to 254 (0 is the empty cell, 255 is reserved by the plane, S50 D3). A
// value's number is its identity in every scene that stores it, so it is never renumbered and
// never reused: `nextValue` ("next_value") is one past the largest number ever given. Rules keep
// the same promise for their ids with `nextId` ("next_id"). Delete a value or a rule and its
// number stays retired.
//
// Rules (R13): `salt` is the rule's own random stream (R19). It is set once when the rule is made
// and never derived from the id or the list position, so moving, copying or regenerating a rule
// keeps its art; a duplicate gets a new id and a new salt (duplicateRule).
//
// Patterns (R14): a square of odd side 1 to 9, centred on the cell being tiled, stored trimmed of
// all-ignore outer rings. In memory the cells are row-major with the TOP row first (as the JSON
// rows are), so cell (row r, column c) tests the cell (x + c - side/2, y + side/2 - r).
//
// Tiles (R20): rules address tiles by id; a document may name them (`"fern_a"`), which parse keeps
// as a name until resolveTileNames finds its id in the rule layer's tileset. write() writes the id
// whenever it is known, so a resolved document stores ids only.
//
// Problems use the tileset's typed shape (TilesetProblem: kind, field, message, fix), the shape of
// the MCP errors (R124).

#include "Export.h"
#include "asset/AssetRef.h"
#include "tilemap/TileTypes.h"
#include "tilemap/Tileset.h"

#include <cstdint>
#include <filesystem>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace jasperengine{

    // the plane's value range (R1): 0 empty, 1-254 values, 255 reserved
    constexpr int TILE_VALUE_EMPTY = 0;
    constexpr int MIN_TILE_VALUE = 1;
    constexpr int MAX_TILE_VALUE = 254;
    // pattern sides: 1, 3, 5, 7 or 9 (R14)
    constexpr int MAX_TILE_PATTERN_SIDE = 9;

    enum class TileValueCollision : uint8_t { None, Solid, OneWay, Sensor };

    struct TileValueDef{
        int value = 0;                       // 1-254, unique, never reused
        std::string name;                    // an identifier, unique in the asset
        std::string color = "#ffffff";       // "#rrggbb"
        std::string group;                   // "" none; values sharing a name form a group (`#Group`)
        TileValueCollision collision = TileValueCollision::None;
        TileOneWayDirection oneWay = TileOneWayDirection::Up;   // one_way only
        int navArea = -1;                    // S19 area; -1: none (R7)
        bool operator==(const TileValueDef& o) const {
            return value == o.value && name == o.name && color == o.color && group == o.group && collision == o.collision && oneWay == o.oneWay &&
                   navArea == o.navArea;
        }
    };

    // a pattern cell's requirement (R14); the tokens of §6.2 in parentheses
    enum class TilePatternKind : uint8_t {
        Ignore,      // "."
        Value,       // "Name": the cell holds the value
        NotValue,    // "!Name": the cell does not hold it (an empty cell passes)
        Group,       // "#Group": the cell's value belongs to the group
        NotGroup,    // "!#Group": it does not (an empty cell passes)
        Any,         // "*": any value (not empty)
        Empty        // "_": empty
    };

    struct TilePatternCell{
        TilePatternKind kind = TilePatternKind::Ignore;
        int value = 0;                       // Value, NotValue: the value's number (renaming a value keeps the pattern)
        std::string group;                   // Group, NotGroup: the group's name
        bool operator==(const TilePatternCell& o) const { return kind == o.kind && value == o.value && group == o.group; }
    };

    struct JASPERENGINE_API TilePattern{
        int side = 1;                        // 1, 3, 5, 7 or 9
        std::vector<TilePatternCell> cells;  // side * side, row-major, top row first
        TilePattern(){ cells.resize(1); }
        const TilePatternCell& at(int row, int column) const { return cells[(size_t)(row * side + column)]; }
        // the offset from the tiled cell of (row, column), y up
        int offsetX(int column) const { return column - side / 2; }
        int offsetY(int row) const { return side / 2 - row; }
        // drops all-ignore outer rings (the stored form, R14)
        void trim();
        bool operator==(const TilePattern& o) const { return side == o.side && cells == o.cells; }
    };

    // a tile by id, or by name until resolved; id NO_TILE and no name: no tile (a hole in a stamp)
    struct TileRef{
        int32_t id = NO_TILE;
        std::string name;
        bool isSet() const { return id >= 0 || !name.empty(); }
        bool operator==(const TileRef& o) const { return id == o.id && name == o.name; }
    };

    struct TileRuleTile{
        TileRef tile;
        float weight = 1.0f;
        bool operator==(const TileRuleTile& o) const { return tile == o.tile && weight == o.weight; }
    };

    // a rectangle of tiles drawn with its anchor cell on the matched cell (R20)
    struct TileRuleStamp{
        int width = 1;
        int height = 1;
        std::vector<TileRef> tiles;          // width * height, row-major, BOTTOM row first (the JSON is top first)
        int anchorX = 0;                     // column
        int anchorY = 0;                     // row, 0 the bottom
        float weight = 1.0f;
        const TileRef& at(int column, int row) const { return tiles[(size_t)(row * width + column)]; }
        bool operator==(const TileRuleStamp& o) const {
            return width == o.width && height == o.height && tiles == o.tiles && anchorX == o.anchorX && anchorY == o.anchorY && weight == o.weight;
        }
    };

    enum class TileRuleMirror : uint8_t { None, X, Y, XY };
    enum class TileRuleChecker : uint8_t { None, Rows, Columns };

    // R15: how a pattern cell outside a bounded Values layer reads
    struct TileOutside{
        enum class Mode : uint8_t {
            Inherit,     // a rule's default: its rule layer's policy (a layer never holds it)
            Extend,      // the nearest cell inside (the layer's default)
            Empty,
            Value,       // `value`
            Fail         // the rule does not match there
        };
        Mode mode = Mode::Inherit;
        int value = 0;
        bool operator==(const TileOutside& o) const { return mode == o.mode && (mode != Mode::Value || value == o.value); }
    };

    struct TileRuleNoise{
        bool enabled = false;
        int scale = 8;                       // cells per lattice step of the first octave, >= 1
        int octaves = 1;                     // 1-4
        uint32_t seed = 0;
        float coverage = 0.5f;               // 0-1: the rule applies where the noise is below it
        bool operator==(const TileRuleNoise& o) const {
            return enabled == o.enabled && (!enabled || (scale == o.scale && octaves == o.octaves && seed == o.seed && coverage == o.coverage));
        }
    };

    struct TileRuleEvery{
        int x = 1;                           // >= 1; 1 and 1: every cell
        int y = 1;
        int offsetX = 0;
        int offsetY = 0;
        bool isDefault() const { return x == 1 && y == 1 && offsetX == 0 && offsetY == 0; }
        bool operator==(const TileRuleEvery& o) const { return x == o.x && y == o.y && offsetX == o.offsetX && offsetY == o.offsetY; }
    };

    struct TileRule{
        int id = -1;                         // unique in the asset, never reused
        uint32_t salt = 0;
        std::string name;
        std::string piece;                   // the template piece that made it (R29), "" none
        bool enabled = true;
        TilePattern pattern;
        std::vector<TileRuleTile> tiles;     // one of tiles and stamps holds the alternatives
        std::vector<TileRuleStamp> stamps;
        bool stop = true;
        TileRuleMirror mirror = TileRuleMirror::None;
        bool rotate = false;
        float chance = 1.0f;                 // 0-1, compared in ten-thousandths (D5)
        TileRuleNoise noise;
        TileRuleEvery every;
        TileRuleChecker checker = TileRuleChecker::None;
        int offsetX = 0;                     // whole pixels, y up (R21)
        int offsetY = 0;
        int jitterMinX = 0;                  // inclusive pixel ranges (R21)
        int jitterMaxX = 0;
        int jitterMinY = 0;
        int jitterMaxY = 0;
        float alpha = 1.0f;                  // 0-1
        TileOutside outside;                 // Inherit: the rule layer's
        bool hasJitter() const { return jitterMinX != 0 || jitterMaxX != 0 || jitterMinY != 0 || jitterMaxY != 0; }
        JASPERENGINE_API bool operator==(const TileRule& o) const;
    };

    struct TileRuleTemplateRef{
        std::string name;                    // "" none; else blob_47, blob_47_godot, sides_16, block_3x3 (R29)
        int originX = 0;                     // the block's first tile, [column, row] in the source sheet
        int originY = 0;
        std::string value;                   // the main value's name
        std::string outer;                   // the optional outer value's name
        bool operator==(const TileRuleTemplateRef& o) const {
            return name == o.name && originX == o.originX && originY == o.originY && value == o.value && outer == o.outer;
        }
    };

    struct TileRuleGroup{
        std::string name;                    // unique in its rule layer
        bool enabled = true;
        bool optional = false;               // applies only on Rule layers listing it (R24)
        std::string color;                   // "" none, else "#rrggbb"
        TileRuleTemplateRef templateRef;
        std::vector<TileRule> rules;
        bool operator==(const TileRuleGroup& o) const {
            return name == o.name && enabled == o.enabled && optional == o.optional && color == o.color && templateRef == o.templateRef && rules == o.rules;
        }
    };

    struct TileRuleLayer{
        std::string name;                    // unique in the asset; a Rule layer's `ruleLayer` names it
        AssetRef tileset;                    // the default tileset of Rule layers made from it (R25)
        TileOutside outside{TileOutside::Mode::Extend, 0};
        std::vector<TileRuleGroup> groups;
        bool operator==(const TileRuleLayer& o) const { return name == o.name && tileset == o.tileset && outside == o.outside && groups == o.groups; }
    };

    struct JASPERENGINE_API TileRulesData{
        int version = 1;
        std::string name;
        int nextValue = MIN_TILE_VALUE;      // "next_value": the number the next new value takes
        int nextId = 0;                      // "next_id": the id the next new rule takes
        std::vector<TileValueDef> values;    // in the table's display order
        std::vector<TileRuleLayer> layers;

        // ---- lookups
        const TileValueDef* findValue(int value) const;
        // a value's number by name; 0 when none
        int findValueByName(std::string_view name) const;
        // some value belongs to the group
        bool hasGroup(std::string_view group) const;
        // the rule layer's index by name; -1 when none
        int findLayer(std::string_view name) const;
        // the group's index in a rule layer; -1 when none
        int findGroup(int layer, std::string_view name) const;
        // the rule with an id, anywhere; null when none (out: its layer, group and index)
        const TileRule* findRule(int id, int* layer = nullptr, int* group = nullptr, int* index = nullptr) const;
        TileRule* findRule(int id, int* layer = nullptr, int* group = nullptr, int* index = nullptr);
        // the largest pattern side among the enabled rules of the layer's enabled groups; optional
        // groups count only when listed in `enabledGroups`, or all when `allOptional` (R23)
        int maxPatternSide(int layer, std::span<const std::string> enabledGroups, bool allOptional) const;

        // ---- edits that keep the never-reuse promises
        // a new value with the next number (null when the 254 numbers are all spent); the caller
        // gives it a unique identifier name
        TileValueDef* addValue(const std::string& name);
        // a new rule at the end of the group, with the next id and the given salt (randomSalt()
        // for a rule a person or an agent creates); null when the layer or group does not exist
        TileRule* addRule(int layer, int group, uint32_t salt);
        // a copy of a rule inserted after it, with a new id and the given salt (R19)
        TileRule* duplicateRule(int id, uint32_t salt);
        // removes the value from the table (its number stays retired); false when absent
        bool removeValue(int value);
        // removes the rule (its id stays retired); false when absent
        bool removeRule(int id);

        bool operator==(const TileRulesData& o) const;
    };

    namespace tilerules{
        // "none" / "solid" / "one_way" / "sensor", "none" / "x" / "y" / "xy", "none" / "rows" / "columns"
        JASPERENGINE_API const char* collisionName(TileValueCollision collision);
        JASPERENGINE_API const char* mirrorName(TileRuleMirror mirror);
        JASPERENGINE_API const char* checkerName(TileRuleChecker checker);
        // a pattern cell's token (§6.2), with the value names of `data`
        JASPERENGINE_API std::string patternToken(const TileRulesData& data, const TilePatternCell& cell);
        // "extend", "empty", "fail" or a value name; "" for Inherit
        JASPERENGINE_API std::string outsideText(const TileRulesData& data, const TileOutside& outside);
        // the identifier rule of value, group and rule layer names: [A-Za-z_][A-Za-z0-9_]*, and not
        // one of the reserved `outside` words (extend, empty, fail)
        JASPERENGINE_API bool isIdentifier(std::string_view name);

        // Parses a document. False on a fatal problem: the text is not JSON or not this format, or a
        // pattern or `outside` names a value the table lacks (kind "unknown_value": the pattern
        // could not be held). Non-fatal problems (an unknown key, a rule without a salt) are added
        // and the document still loads. Missing values' numbers and missing rule ids are given from
        // next_value / next_id after the explicit ones; a rule without a salt gets one derived from
        // its id once (warned: write() then stores it, so it never changes again). next_value and
        // next_id are raised above every number present.
        JASPERENGINE_API bool parse(std::string_view text, TileRulesData& out, std::vector<TilesetProblem>& problems);
        // The document: keys in §6.2's order (document: version, name, next_value, next_id, values,
        // layers; value: value, name, color, group, collision, nav_area; layer: name, tileset,
        // outside, groups; group: name, enabled, optional, color, template, rules; rule: id, salt,
        // name, piece, enabled, pattern, stop, mirror, rotate, tiles, stamps, chance, every,
        // checker, offset, jitter, noise, alpha, outside), keys at their defaults left out, values
        // and layers one per line, groups and rules one per line inside their layer; groups and
        // rules in list order (R139). parse(write(d)) == d, and write(parse(t)) == t for what
        // write produced.
        JASPERENGINE_API std::string write(const TileRulesData& data);
        // R32's checks with their fixes: values outside 1 to 254 (invalid_value), duplicate value,
        // group, layer or rule names (duplicate_name) and ids (duplicate_id), names that are not
        // identifiers (invalid_name), patterns that are not an odd square of side <= 9
        // (invalid_pattern), a pattern or outside naming a value or group the table lacks
        // (unknown_value, unknown_group), rules with no tiles or stamps (no_tiles), out-of-range
        // chance, alpha, noise, every or colours (invalid_value), next_value / next_id not above
        // what is used (invalid_next_value, invalid_next_id), a tile name never resolved
        // (missing_tile). With `tilesets` (one per rule layer, null to skip one), every tile id
        // and name must exist in that layer's tileset (missing_tile).
        JASPERENGINE_API void validate(const TileRulesData& data, std::vector<TilesetProblem>& problems,
                                       const std::vector<const TilesetData*>* tilesets = nullptr);
        // Turns the tile names of rule layer `layer` into ids of `tileset` (R20: written by name,
        // stored by id); a name the tileset lacks stays a name and adds a missing_tile problem.
        // Returns the count of names resolved.
        JASPERENGINE_API size_t resolveTileNames(TileRulesData& data, int layer, const TilesetData& tileset, std::vector<TilesetProblem>& problems);
        // the document has a tile still held by name
        JASPERENGINE_API bool hasTileNames(const TileRulesData& data, int layer);

        // a fresh 32-bit salt from the system's entropy (a rule a person or an agent creates)
        JASPERENGINE_API uint32_t randomSalt();
        // the salt a document without one gives a rule: a fixed function of its id, used once at
        // parse (then written, so it stays even when the rule is copied)
        JASPERENGINE_API uint32_t derivedSalt(int id);

        // write() through io::writeFileAtomic (R139); false with the reason
        JASPERENGINE_API bool saveFile(const std::filesystem::path& path, const TileRulesData& data, std::string& error);
    }

}

#endif // TILEMAP_TILE_RULES_H
