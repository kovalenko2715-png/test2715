// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

#include "tilemap/TileRuleTemplates.h"

#include "tilemap/TerrainTemplates.h"

#include <algorithm>
#include <array>
#include <utility>

namespace jasperengine::editor::tilemap {

    namespace {

        // the peering slots n ne e se s sw w nw as cell steps, y up (tilegrid's square directions)
        constexpr int TRT_STEPS[8][2] = {{0, 1}, {1, 1}, {1, 0}, {1, -1}, {0, -1}, {-1, -1}, {-1, 0}, {-1, 1}};

        // a slot's requirement while a pattern is built
        enum class TrtNeed : int8_t { Ignore, Value, Not };

        TilesetProblem trtProblem(const char* kind, const std::string& field, const std::string& message, const std::string& fix) {
            return TilesetProblem{kind, field, message, fix};
        }

        TilePatternCell trtValueCell(int value, bool negated) {
            TilePatternCell cell;
            cell.kind = negated ? TilePatternKind::NotValue : TilePatternKind::Value;
            cell.value = value;
            return cell;
        }

        // a 3x3 pattern (trimmed) with the main value in the centre and one requirement per slot;
        // "not the value" becomes the outer value when there is one
        TilePattern trtPattern(int value, int outer, const std::array<TrtNeed, 8>& needs) {
            TilePattern pattern;
            pattern.side = 3;
            pattern.cells.assign(9, TilePatternCell());
            pattern.cells[4] = trtValueCell(value, false);
            for (int slot = 0; slot < 8; slot++) {
                if (needs[(size_t)slot] == TrtNeed::Ignore) continue;
                const int row = 1 - TRT_STEPS[slot][1], column = 1 + TRT_STEPS[slot][0];
                pattern.cells[(size_t)(row * 3 + column)] =
                    needs[(size_t)slot] == TrtNeed::Value ? trtValueCell(value, false) : (outer > 0 ? trtValueCell(outer, false) : trtValueCell(value, true));
            }
            pattern.trim();
            return pattern;
        }

        int trtConstrained(const TilePattern& pattern) {
            int count = 0;
            for (const TilePatternCell& cell : pattern.cells) count += cell.kind != TilePatternKind::Ignore ? 1 : 0;
            return count;
        }

        // §6.6's order: the most constrained first, then by name, "full" last
        void trtSortPieces(std::vector<RuleTemplatePiece>& pieces) {
            std::stable_sort(pieces.begin(), pieces.end(), [](const RuleTemplatePiece& a, const RuleTemplatePiece& b) {
                const bool fullA = a.name == "full", fullB = b.name == "full";
                if (fullA != fullB) return fullB;
                const int ca = trtConstrained(a.pattern), cb = trtConstrained(b.pattern);
                if (ca != cb) return ca > cb;
                return a.name < b.name;
            });
        }

        // the tile of a block cell, found as terrain::applyTemplate finds it: texture sources by grid
        // position from the origin, other sources the tiles after the origin in id order
        int32_t trtBlockTile(const TilesetData& tileset, const TileDef& origin, int columns, int column, int row) {
            const TilesetSource* source = tileset.findSource(origin.source);
            if (source && source->kind == TilesetSourceKind::Texture) {
                for (const TileDef& tile : tileset.tiles) {
                    if (tile.source == origin.source && tile.atX == origin.atX + column && tile.atY == origin.atY + row) return tile.id;
                }
                return NO_TILE;
            }
            size_t index = 0;
            std::vector<int32_t> inSource;
            for (const TileDef& tile : tileset.tiles) {
                if (tile.source != origin.source) continue;
                if (tile.id == origin.id) index = inSource.size();
                inSource.push_back(tile.id);
            }
            const size_t wanted = index + (size_t)row * (size_t)columns + (size_t)column;
            return wanted < inSource.size() ? inSource[wanted] : NO_TILE;
        }

        bool trtHexShape(TileShape shape) {
            return shape == TileShape::HexPointy || shape == TileShape::HexFlat;
        }

        bool trtBlockPieces(const TilesetData& tileset, const RuleTemplateOptions& options, std::vector<RuleTemplatePiece>& out, std::vector<TilesetProblem>& problems) {
            const TileDef* origin = tileset.findTile(options.originTile);
            if (!origin) {
                problems.push_back(trtProblem("unknown_tile", "origin", "there is no tile " + std::to_string(options.originTile), "use the id of the block's top-left tile"));
                return false;
            }
            // (column, row) in the block, the sides that must not hold the value (n e s w), the name
            struct BlockCell {
                int column;
                int row;
                bool notN, notE, notS, notW;
                const char* name;
            };
            static constexpr BlockCell CELLS[9] = {
                {0, 0, true, false, false, true, "corner_nw"}, {1, 0, true, false, false, false, "edge_n"}, {2, 0, true, true, false, false, "corner_ne"},
                {0, 1, false, false, false, true, "edge_w"},   {1, 1, false, false, false, false, "full"},  {2, 1, false, true, false, false, "edge_e"},
                {0, 2, false, false, true, true, "corner_sw"}, {1, 2, false, false, true, false, "edge_s"}, {2, 2, false, true, true, false, "corner_se"},
            };
            for (const BlockCell& cell : CELLS) {
                const int32_t tile = trtBlockTile(tileset, *origin, 3, cell.column, cell.row);
                if (tile == NO_TILE) {
                    problems.push_back(trtProblem("unknown_tile", "origin", "the block has no tile at column " + std::to_string(cell.column) + ", row " + std::to_string(cell.row),
                                                  "slice the source so that the whole 3x3 block exists"));
                    return false;
                }
                std::array<TrtNeed, 8> needs;
                needs.fill(TrtNeed::Ignore);
                if (cell.notN) needs[0] = TrtNeed::Not;
                if (cell.notE) needs[2] = TrtNeed::Not;
                if (cell.notS) needs[4] = TrtNeed::Not;
                if (cell.notW) needs[6] = TrtNeed::Not;
                out.push_back(RuleTemplatePiece{cell.name, trtPattern(options.value, options.outer, needs), {tile}});
            }
            return true;
        }

        // blob and sides: the layout's peering, read from a scratch copy of the tileset that S50's
        // template filled
        bool trtTerrainPieces(const TilesetData& tileset, const RuleTemplateOptions& options, std::vector<RuleTemplatePiece>& out, std::vector<TilesetProblem>& problems) {
            const bool sides = options.kind == RuleTemplate::Sides16;
            TilesetData scratch = tileset;
            TerrainSetDef set;
            set.name = "template";
            set.mode = sides ? TerrainMode::Sides : TerrainMode::Blob;
            set.terrains.push_back(TerrainDef{"value", "#ffffff"});
            scratch.terrainSets.push_back(set);
            const int setIndex = (int)scratch.terrainSets.size() - 1;
            TerrainTemplateOptions templateOptions;
            templateOptions.terrain = 0;
            templateOptions.assignNames = false;
            const TerrainTemplate layout = sides ? TerrainTemplate::Sides16 : (options.kind == RuleTemplate::Blob47Godot ? TerrainTemplate::Blob47Godot : TerrainTemplate::Blob47);
            if (!terrain::applyTemplate(scratch, setIndex, layout, options.originTile, templateOptions, problems)) return false;

            std::map<std::string, size_t> byName;
            for (const TileDef& tile : scratch.tiles) {
                if (tile.terrain.set != setIndex) continue;
                std::array<TrtNeed, 8> needs;
                needs.fill(TrtNeed::Ignore);
                std::string name;
                if (sides) {
                    int index = 0;
                    for (int bit = 0; bit < 4; bit++) {
                        const bool on = tile.terrain.peering[(size_t)(bit * 2)] == 0;
                        needs[(size_t)(bit * 2)] = on ? TrtNeed::Value : TrtNeed::Not;
                        index |= on ? (1 << bit) : 0;
                    }
                    name = index == 15 ? "full" : "sides_" + std::to_string(index);
                } else {
                    int mask = 0;
                    for (int slot = 0; slot < 8; slot++) mask |= tile.terrain.peering[(size_t)slot] == 0 ? (1 << slot) : 0;
                    for (int slot = 0; slot < 8; slot += 2) needs[(size_t)slot] = (mask & (1 << slot)) ? TrtNeed::Value : TrtNeed::Not;
                    // S50 R24: a corner counts only between two sides holding the value
                    for (int corner = 1; corner < 8; corner += 2) {
                        if ((mask & (1 << (corner - 1))) && (mask & (1 << ((corner + 1) % 8))))
                            needs[(size_t)corner] = (mask & (1 << corner)) ? TrtNeed::Value : TrtNeed::Not;
                    }
                    name = mask == 255 ? "full" : "blob_" + std::to_string(mask);
                }
                auto found = byName.find(name);
                if (found == byName.end()) {
                    byName.emplace(name, out.size());
                    out.push_back(RuleTemplatePiece{name, trtPattern(options.value, options.outer, needs), {tile.id}});
                } else {
                    out[found->second].tiles.push_back(tile.id);
                }
            }
            return true;
        }

        std::string trtValueName(const TileRulesData& data, int value) {
            const TileValueDef* def = data.findValue(value);
            return def ? def->name : std::string();
        }

        // the tiles the template recorded in a group would give each piece now (empty when the
        // record no longer resolves)
        std::map<std::string, std::vector<int32_t>> trtRecordedTiles(const TileRulesData& data, const TileRuleGroup& group, const TilesetData& tileset) {
            std::map<std::string, std::vector<int32_t>> tiles;
            RuleTemplateOptions options;
            if (!parseRuleTemplate(group.templateRef.name, options.kind)) return tiles;
            options.originTile = tileAtSheet(tileset, group.templateRef.originX, group.templateRef.originY);
            options.value = data.findValueByName(group.templateRef.value);
            options.outer = group.templateRef.outer.empty() ? 0 : data.findValueByName(group.templateRef.outer);
            if (options.originTile == NO_TILE || options.value == 0) return tiles;
            std::vector<RuleTemplatePiece> pieces;
            std::vector<TilesetProblem> ignored;
            if (!ruleTemplatePieces(tileset, options, pieces, ignored)) return tiles;
            for (const RuleTemplatePiece& piece : pieces) tiles[piece.name] = piece.tiles;
            return tiles;
        }

        bool trtContains(const std::vector<int32_t>& list, int32_t id) {
            return std::find(list.begin(), list.end(), id) != list.end();
        }

        bool trtLayerValid(const TileRulesData& data, int layer, std::vector<TilesetProblem>& problems) {
            if (layer >= 0 && (size_t)layer < data.layers.size()) return true;
            std::string names;
            for (const TileRuleLayer& known : data.layers) names += (names.empty() ? "" : ", ") + known.name;
            problems.push_back(trtProblem("unknown_rule_layer", "layer", "the asset has no rule layer " + std::to_string(layer),
                                          names.empty() ? std::string("add a rule layer first") : "use one of: " + names));
            return false;
        }

        // the tile at (shiftX, shiftY) from `id` in its source sheet; NO_TILE when none
        int32_t trtShifted(const TilesetData& tileset, int32_t id, int shiftX, int shiftY) {
            const TileDef* tile = tileset.findTile(id);
            if (!tile) return NO_TILE;
            if (shiftX == 0 && shiftY == 0) return id;
            for (const TileDef& other : tileset.tiles) {
                if (other.source == tile->source && other.atX == tile->atX + shiftX && other.atY == tile->atY + shiftY) return other.id;
            }
            return NO_TILE;
        }

        // maps values and moves tiles of one copied rule; false with a problem
        bool trtRemapRule(TileRule& rule, const TilesetData& tileset, const RuleRemapOptions& options, const std::string& where, std::vector<TilesetProblem>& problems) {
            const auto mapped = [&](int value) {
                auto it = options.values.find(value);
                return it == options.values.end() ? value : it->second;
            };
            for (TilePatternCell& cell : rule.pattern.cells) {
                if (cell.kind == TilePatternKind::Value || cell.kind == TilePatternKind::NotValue) cell.value = mapped(cell.value);
            }
            if (rule.outside.mode == TileOutside::Mode::Value) rule.outside.value = mapped(rule.outside.value);
            const auto move = [&](TileRef& ref, const std::string& field) {
                if (!ref.isSet()) return true;
                if (ref.id < 0) {
                    problems.push_back(trtProblem("missing_tile", field, "the tile \"" + ref.name + "\" is held by name and was never resolved",
                                                  "name a tile of the rule layer's tileset, or give its id"));
                    return false;
                }
                const int32_t moved = trtShifted(tileset, ref.id, options.shiftX, options.shiftY);
                if (moved == NO_TILE) {
                    problems.push_back(trtProblem("missing_tile", field,
                                                  "tile " + std::to_string(ref.id) + " moved by [" + std::to_string(options.shiftX) + ", " + std::to_string(options.shiftY) +
                                                      "] lands on no tile of the tileset",
                                                  "use a shift whose every tile exists in the sheet, or slice the sheet further"));
                    return false;
                }
                ref.id = moved;
                ref.name.clear();
                return true;
            };
            for (size_t t = 0; t < rule.tiles.size(); t++) {
                if (!move(rule.tiles[t].tile, where + ".tiles[" + std::to_string(t) + "]")) return false;
            }
            for (size_t s = 0; s < rule.stamps.size(); s++) {
                for (TileRef& ref : rule.stamps[s].tiles) {
                    if (!move(ref, where + ".stamps[" + std::to_string(s) + "]")) return false;
                }
            }
            return true;
        }

        bool trtRemapGroup(TileRulesData& data, TileRuleGroup& group, const TilesetData& tileset, const RuleRemapOptions& options, const SaltSource& salt,
                           const std::string& where, std::vector<TilesetProblem>& problems) {
            for (size_t r = 0; r < group.rules.size(); r++) {
                TileRule& rule = group.rules[r];
                if (!trtRemapRule(rule, tileset, options, where + ".rules[" + std::to_string(r) + "] (rule " + std::to_string(rule.id) + ")", problems)) return false;
                rule.id = data.nextId++;
                rule.salt = salt();
            }
            if (!group.templateRef.name.empty()) {
                const auto mappedName = [&](const std::string& name) {
                    const int value = data.findValueByName(name);
                    auto it = options.values.find(value);
                    return value == 0 || it == options.values.end() ? name : trtValueName(data, it->second);
                };
                group.templateRef.value = mappedName(group.templateRef.value);
                if (!group.templateRef.outer.empty()) group.templateRef.outer = mappedName(group.templateRef.outer);
                group.templateRef.originX += options.shiftX;
                group.templateRef.originY += options.shiftY;
            }
            return true;
        }

    }

    const char* ruleTemplateName(RuleTemplate value) {
        switch (value) {
            case RuleTemplate::Blob47: return "blob_47";
            case RuleTemplate::Blob47Godot: return "blob_47_godot";
            case RuleTemplate::Sides16: return "sides_16";
            case RuleTemplate::Block3x3: return "block_3x3";
        }
        return "block_3x3";
    }

    bool parseRuleTemplate(std::string_view text, RuleTemplate& out) {
        for (RuleTemplate value : {RuleTemplate::Blob47, RuleTemplate::Blob47Godot, RuleTemplate::Sides16, RuleTemplate::Block3x3}) {
            if (text == ruleTemplateName(value)) {
                out = value;
                return true;
            }
        }
        return false;
    }

    void ruleTemplateSize(RuleTemplate value, int& columns, int& rows) {
        switch (value) {
            case RuleTemplate::Blob47: terrain::templateSize(TerrainTemplate::Blob47, columns, rows); return;
            case RuleTemplate::Blob47Godot: terrain::templateSize(TerrainTemplate::Blob47Godot, columns, rows); return;
            case RuleTemplate::Sides16: terrain::templateSize(TerrainTemplate::Sides16, columns, rows); return;
            case RuleTemplate::Block3x3: columns = 3; rows = 3; return;
        }
        columns = 0;
        rows = 0;
    }

    bool ruleTemplatePieces(const TilesetData& tileset, const RuleTemplateOptions& options, std::vector<RuleTemplatePiece>& out, std::vector<TilesetProblem>& problems) {
        out.clear();
        if (trtHexShape(tileset.shape)) {
            problems.push_back(trtProblem("invalid_peering", "template", "templates cover square and isometric tiles only", "write the rules of hexagon tiles by hand"));
            return false;
        }
        const bool ok = options.kind == RuleTemplate::Block3x3 ? trtBlockPieces(tileset, options, out, problems) : trtTerrainPieces(tileset, options, out, problems);
        if (!ok) {
            out.clear();
            return false;
        }
        trtSortPieces(out);
        return true;
    }

    int32_t tileAtSheet(const TilesetData& tileset, int column, int row) {
        for (const TileDef& tile : tileset.tiles) {
            if (tile.atX == column && tile.atY == row) return tile.id;
        }
        return NO_TILE;
    }

    bool applyRuleTemplate(TileRulesData& data, int layer, const std::string& group, const TilesetData& tileset, const RuleTemplateOptions& options,
                           const SaltSource& salt, std::vector<TilesetProblem>& problems) {
        if (!trtLayerValid(data, layer, problems)) return false;
        if (!data.findValue(options.value)) {
            problems.push_back(trtProblem("unknown_value", "template.value", "the template's value " + std::to_string(options.value) + " is not in the table", "add the value first"));
            return false;
        }
        if (options.outer != 0 && (!data.findValue(options.outer) || options.outer == options.value)) {
            problems.push_back(trtProblem("unknown_value", "template.outer", "the outer value must be another value of the table", "name another value, or leave outer out"));
            return false;
        }
        if (!tilerules::isIdentifier(group)) {
            problems.push_back(trtProblem("invalid_name", "template.group", "\"" + group + "\" is not an identifier", "name the group, e.g. Ground"));
            return false;
        }
        std::vector<RuleTemplatePiece> pieces;
        if (!ruleTemplatePieces(tileset, options, pieces, problems)) return false;

        TileRulesData result = data;
        TileRuleLayer& ruleLayer = result.layers[(size_t)layer];
        int index = result.findGroup(layer, group);
        if (index >= 0 && ruleLayer.groups[(size_t)index].templateRef.name.empty() && !ruleLayer.groups[(size_t)index].rules.empty()) {
            problems.push_back(trtProblem("duplicate_name", "template.group", "the group \"" + group + "\" exists and no template made it",
                                          "name a new group, or remove the old one first"));
            return false;
        }
        if (index < 0) {
            TileRuleGroup created;
            created.name = group;
            created.color = result.findValue(options.value)->color;
            ruleLayer.groups.push_back(std::move(created));
            index = (int)ruleLayer.groups.size() - 1;
        }
        TileRuleGroup& target = ruleLayer.groups[(size_t)index];

        // what regeneration keeps (R29): the old rules by piece, and the tiles their template gave
        std::map<std::string, const TileRule*> oldByPiece;
        std::vector<TileRule> handMade;
        for (const TileRule& rule : target.rules) {
            if (rule.piece.empty()) handMade.push_back(rule);
            else oldByPiece.emplace(rule.piece, &rule);
        }
        const std::map<std::string, std::vector<int32_t>> recorded =
            target.templateRef.name.empty() ? std::map<std::string, std::vector<int32_t>>() : trtRecordedTiles(result, target, tileset);

        std::vector<TileRule> rules;
        rules.reserve(pieces.size() + handMade.size());
        for (const RuleTemplatePiece& piece : pieces) {
            TileRule rule;
            rule.piece = piece.name;
            rule.pattern = piece.pattern;
            for (int32_t tile : piece.tiles) {
                TileRuleTile alternative;
                alternative.tile.id = tile;
                rule.tiles.push_back(alternative);
            }
            auto old = oldByPiece.find(piece.name);
            if (old != oldByPiece.end()) {
                rule.id = old->second->id;
                rule.salt = old->second->salt;
                auto given = recorded.find(piece.name);
                for (const TileRuleTile& alternative : old->second->tiles) {
                    const bool fromTemplate = alternative.tile.id >= 0 && given != recorded.end() && trtContains(given->second, alternative.tile.id);
                    const bool already = alternative.tile.id >= 0 && trtContains(piece.tiles, alternative.tile.id);
                    if (!fromTemplate && !already) rule.tiles.push_back(alternative);
                }
            } else {
                rule.id = result.nextId++;
                rule.salt = salt();
            }
            rules.push_back(std::move(rule));
        }
        for (TileRule& rule : handMade) rules.push_back(std::move(rule));
        target.rules = std::move(rules);

        const TileDef* origin = tileset.findTile(options.originTile);
        target.templateRef.name = ruleTemplateName(options.kind);
        target.templateRef.originX = origin->atX;
        target.templateRef.originY = origin->atY;
        target.templateRef.value = trtValueName(result, options.value);
        target.templateRef.outer = options.outer ? trtValueName(result, options.outer) : std::string();
        data = std::move(result);
        return true;
    }

    bool groupFromTerrainSet(TileRulesData& data, int layer, const std::string& group, const TilesetData& tileset, int set, const std::vector<int>& valueOfTerrain,
                             const SaltSource& salt, std::vector<TilesetProblem>& problems) {
        if (!trtLayerValid(data, layer, problems)) return false;
        if (set < 0 || (size_t)set >= tileset.terrainSets.size()) {
            problems.push_back(trtProblem("unknown_terrain", "from_terrain_set.set", "the tileset has no terrain set " + std::to_string(set), "name a terrain set of the tileset"));
            return false;
        }
        const TerrainSetDef& setDef = tileset.terrainSets[(size_t)set];
        if (setDef.mode == TerrainMode::DualGrid) {
            problems.push_back(trtProblem("invalid_peering", "from_terrain_set.set",
                                          "\"" + setDef.name + "\" is a dual_grid set: its tiles sit between four cells, which no pattern centred on one cell describes",
                                          "convert a blob or sides set, or write the rules by hand"));
            return false;
        }
        if (trtHexShape(tileset.shape)) {
            problems.push_back(trtProblem("invalid_peering", "from_terrain_set.set", "hexagon tiles have no square pattern", "write the rules of hexagon tiles by hand"));
            return false;
        }
        if (valueOfTerrain.size() != setDef.terrains.size()) {
            problems.push_back(trtProblem("unknown_value", "from_terrain_set.values", "each of the set's " + std::to_string(setDef.terrains.size()) + " terrains needs a value",
                                          "map every terrain of the set to a value"));
            return false;
        }
        for (size_t t = 0; t < valueOfTerrain.size(); t++) {
            if (!data.findValue(valueOfTerrain[t])) {
                problems.push_back(trtProblem("unknown_value", "from_terrain_set.values." + setDef.terrains[t].name, "the terrain \"" + setDef.terrains[t].name + "\" maps to no value of the table",
                                              "add the value first, or map the terrain to one"));
                return false;
            }
        }
        if (!tilerules::isIdentifier(group)) {
            problems.push_back(trtProblem("invalid_name", "from_terrain_set.group", "\"" + group + "\" is not an identifier", "name the group, e.g. Ground"));
            return false;
        }
        if (data.findGroup(layer, group) >= 0) {
            problems.push_back(trtProblem("duplicate_name", "from_terrain_set.group", "the rule layer already has a group \"" + group + "\"", "name a new group"));
            return false;
        }

        struct TrtCandidate {
            TilePattern pattern;
            std::vector<const TileDef*> tiles;
            int constrained = 0;
            int positive = 0;
        };
        std::vector<TrtCandidate> candidates;
        const bool sidesOnly = setDef.mode == TerrainMode::Sides;
        const auto valueCell = [&](int16_t peering, int own) {
            return peering == PEERING_NONE ? trtValueCell(own, true) : trtValueCell(valueOfTerrain[(size_t)peering], false);
        };
        const auto known = [&](int16_t peering) { return peering == PEERING_NONE || (peering >= 0 && (size_t)peering < setDef.terrains.size()); };
        for (const TileDef& tile : tileset.tiles) {
            if (tile.terrain.set != set || tile.terrain.center < 0 || (size_t)tile.terrain.center >= setDef.terrains.size()) continue;
            const int16_t center = (int16_t)tile.terrain.center;
            const int own = valueOfTerrain[(size_t)center];
            TilePattern pattern;
            pattern.side = 3;
            pattern.cells.assign(9, TilePatternCell());
            pattern.cells[4] = trtValueCell(own, false);
            const auto put = [&](int slot, const TilePatternCell& cell) {
                pattern.cells[(size_t)((1 - TRT_STEPS[slot][1]) * 3 + 1 + TRT_STEPS[slot][0])] = cell;
            };
            const std::array<int16_t, MAX_PEERING_SLOTS>& peering = tile.terrain.peering;
            for (int slot = 0; slot < 8; slot += 2) {
                if (peering[(size_t)slot] != PEERING_ANY && known(peering[(size_t)slot])) put(slot, valueCell(peering[(size_t)slot], own));
            }
            if (!sidesOnly) {
                // the terrain solver sees a corner only between two sides of the cell's own terrain
                for (int corner = 1; corner < 8; corner += 2) {
                    const int16_t value = peering[(size_t)corner];
                    if (value == PEERING_ANY || !known(value)) continue;
                    if (peering[(size_t)(corner - 1)] == center && peering[(size_t)((corner + 1) % 8)] == center) put(corner, valueCell(value, own));
                }
            }
            pattern.trim();
            auto same = std::find_if(candidates.begin(), candidates.end(), [&](const TrtCandidate& c) { return c.pattern == pattern; });
            if (same != candidates.end()) {
                same->tiles.push_back(&tile);
                continue;
            }
            TrtCandidate candidate;
            candidate.pattern = pattern;
            candidate.tiles.push_back(&tile);
            for (const TilePatternCell& cell : pattern.cells) {
                candidate.constrained += cell.kind != TilePatternKind::Ignore ? 1 : 0;
                candidate.positive += cell.kind == TilePatternKind::Value ? 1 : 0;
            }
            candidates.push_back(std::move(candidate));
        }
        std::stable_sort(candidates.begin(), candidates.end(), [](const TrtCandidate& a, const TrtCandidate& b) {
            if (a.constrained != b.constrained) return a.constrained > b.constrained;
            if (a.positive != b.positive) return a.positive > b.positive;
            return a.tiles.front()->id < b.tiles.front()->id;
        });

        TileRulesData result = data;
        TileRuleGroup created;
        created.name = group;
        created.color = setDef.terrains.empty() ? std::string() : setDef.terrains.front().color.substr(0, 7);
        for (const TrtCandidate& candidate : candidates) {
            TileRule rule;
            rule.id = result.nextId++;
            rule.salt = salt();
            rule.pattern = candidate.pattern;
            // the terrain solver never picks a tile of probability 0 among others (weightedPick),
            // but shows it when it is the only one
            bool anyPositive = false;
            for (const TileDef* tile : candidate.tiles) anyPositive = anyPositive || tile->probability > 0.0f;
            for (const TileDef* tile : candidate.tiles) {
                if (anyPositive && !(tile->probability > 0.0f)) continue;
                TileRuleTile alternative;
                alternative.tile.id = tile->id;
                alternative.weight = anyPositive ? tile->probability : 1.0f;
                rule.tiles.push_back(alternative);
                if (!anyPositive) break;
            }
            created.rules.push_back(std::move(rule));
        }
        result.layers[(size_t)layer].groups.push_back(std::move(created));
        data = std::move(result);
        return true;
    }

    bool duplicateAndRemap(TileRulesData& data, const TilesetData& tileset, const RuleRemapOptions& options, const SaltSource& salt,
                           std::vector<TilesetProblem>& problems) {
        if (!trtLayerValid(data, options.layer, problems)) return false;
        for (const auto& [from, to] : options.values) {
            if (!data.findValue(from) || !data.findValue(to)) {
                problems.push_back(trtProblem("unknown_value", "remap.values", "the value map names " + std::to_string(data.findValue(from) ? to : from) + ", which the table lacks",
                                              "map values of the table"));
                return false;
            }
        }
        if (!tilerules::isIdentifier(options.name)) {
            problems.push_back(trtProblem("invalid_name", "remap.name", "\"" + options.name + "\" is not an identifier", "name the copy, e.g. Stone"));
            return false;
        }
        TileRulesData result = data;
        if (!options.group.empty()) {
            const int index = result.findGroup(options.layer, options.group);
            if (index < 0) {
                problems.push_back(trtProblem("unknown_group", "remap.group", "the rule layer \"" + result.layers[(size_t)options.layer].name + "\" has no group \"" + options.group + "\"",
                                              "name a group of that rule layer"));
                return false;
            }
            if (result.findGroup(options.layer, options.name) >= 0) {
                problems.push_back(trtProblem("duplicate_name", "remap.name", "the rule layer already has a group \"" + options.name + "\"", "name the copy something new"));
                return false;
            }
            TileRuleGroup copy = result.layers[(size_t)options.layer].groups[(size_t)index];
            copy.name = options.name;
            if (!trtRemapGroup(result, copy, tileset, options, salt, "remap (group " + options.group + ")", problems)) return false;
            std::vector<TileRuleGroup>& groups = result.layers[(size_t)options.layer].groups;
            groups.insert(groups.begin() + index + 1, std::move(copy));
        } else {
            if (result.findLayer(options.name) >= 0) {
                problems.push_back(trtProblem("duplicate_name", "remap.name", "the asset already has a rule layer \"" + options.name + "\"", "name the copy something new"));
                return false;
            }
            TileRuleLayer copy = result.layers[(size_t)options.layer];
            copy.name = options.name;
            if (copy.outside.mode == TileOutside::Mode::Value) {
                auto it = options.values.find(copy.outside.value);
                if (it != options.values.end()) copy.outside.value = it->second;
            }
            for (size_t g = 0; g < copy.groups.size(); g++) {
                if (!trtRemapGroup(result, copy.groups[g], tileset, options, salt, "remap (group " + copy.groups[g].name + ")", problems)) return false;
            }
            result.layers.insert(result.layers.begin() + options.layer + 1, std::move(copy));
        }
        data = std::move(result);
        return true;
    }

}
