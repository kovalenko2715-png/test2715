// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

// LDtk's IntGrid values and auto-layer rules as a Tile Rules document (docs/specs/S106-level-design.md
// R70, R71, §6.2). LDtk evaluates groups and rules in list order, the first on top, and a matching
// "break on match" rule ends a cell, which is R16; so groups and rules keep their order.
//
// LDtk counts rows down from the level's top; the plan's cells are y up with LDtk's row r at
// y = -1 - r (ImportPlan.h). Pattern rows are top first in both, so they stay as they are; pixel
// offsets and jitter change sign on y; `every` offsets move to the y-up row numbers. With those, a
// rule that has no chance, noise, jitter or alternatives makes exactly LDtk's baked tiles under
// tilerules::solve (R71, AC20). A checker converts only where the solver's reading of it
// (TileRuleSolver.cpp: the test shifted by the other axis's block parity) gives LDtk's cells, and
// where the two differ by design the rule converts and is named "rule_inexact".

#include "tilemap/import/LdtkLevelDesign.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <set>
#include <utility>

namespace jasperengine::editor::tilemapimport::detail {

    namespace {

        using nlohmann::json;
        using nlohmann::ordered_json;

        // LDtk's pattern codes: v a value, -v not that value, (g + 1) * 1000 a group, these two any and empty
        constexpr int64_t kLdtkAnything = 1000001;

        // A rule's salt (R19): stable across re-imports, so the same file draws the same art
        uint32_t ldtkRuleSalt(int64_t layerUid, int64_t ruleUid) {
            const std::string key = "ldtk/" + std::to_string(layerUid) + "/" + std::to_string(ruleUid);
            uint32_t hash = 2166136261u;
            for (char c : key) {
                hash ^= static_cast<uint8_t>(c);
                hash *= 16777619u;
            }
            return hash == 0 ? 1u : hash;   // a salt is never 0
        }

        int64_t ldtkFloorMod(int64_t a, int64_t m) {
            const int64_t r = a % m;
            return r < 0 ? r + m : r;
        }

        std::string ldtkUniqueName(const std::string& name, const std::string& separator, std::set<std::string>& taken) {
            if (taken.insert(name).second) return name;
            for (int i = 2;; i++) {
                std::string candidate = name + separator + std::to_string(i);
                if (taken.insert(candidate).second) return candidate;
            }
        }

        bool ldtkWhole(double v) {
            return std::fabs(v - std::round(v)) < 1.0e-9;
        }

        class LdtkRuleConverter {
        public:
            LdtkRuleConverter(const std::map<int64_t, int>& tilesetIndices, ImportPlan& plan, const SourceContext& ctx): tilesetIndices(tilesetIndices), plan(plan), ctx(ctx) {}

            LdtkConvertedRules run(const json& def, const std::string& path, const std::vector<LdtkRuleLayerSource>& ruleLayers) {
                LdtkConvertedRules out;
                ImportRuleAsset& asset = out.asset;
                asset.name = getString(def, "identifier", "Values", ctx, path);
                asset.sourceUid = getInt(def, "uid", 0, ctx, path);
                readGroups(def, path);
                const int maxValue = readValues(def, path, asset);

                ordered_json& doc = asset.document;
                doc["version"] = 1;
                doc["name"] = asset.name;
                doc["next_value"] = std::min(maxValue + 1, 255);
                doc["next_id"] = 1;
                doc["values"] = ordered_json::array();
                for (const ImportValueDef& v : asset.values) {
                    ordered_json value;
                    value["value"] = v.value;
                    value["name"] = v.name;
                    value["color"] = v.color;
                    if (!v.group.empty()) value["group"] = v.group;
                    doc["values"].push_back(std::move(value));
                }
                doc["layers"] = ordered_json::array();
                for (const LdtkRuleLayerSource& layer : ruleLayers) doc["layers"].push_back(convertLayer(*layer.def, layer.path, asset, out));
                doc["next_id"] = maxId + 1;

                if (randomRules > 0) {
                    asset.notes.push_back(std::to_string(randomRules) + " rules choose at random (chance, several tiles or stamps, jitter): a rules import draws other choices than the file's baked tiles");
                }
                if (noiseRules > 0) {
                    asset.notes.push_back(std::to_string(noiseRules) + " rules use LDtk's Perlin filter: Tile Rules noise covers half the cells too, in another pattern");
                }
                return out;
            }

        private:
            const std::map<int64_t, int>& tilesetIndices;
            ImportPlan& plan;
            const SourceContext& ctx;
            std::map<int64_t, std::string> valueNames;   // LDtk value -> name in the table
            std::map<int64_t, std::string> groupNames;   // LDtk value group uid -> name
            int64_t maxId = 0;
            int randomRules = 0;
            int noiseRules = 0;
            bool exact = true;   // the rule layer being converted reproduces LDtk's tiles

            void note(std::string kind, std::string name, std::string reason, int64_t count = 1) {
                plan.notImported.push_back({std::move(kind), std::move(name), std::move(reason), count});
            }

            void readGroups(const json& def, const std::string& path) {
                const json* groups = findKey(def, "intGridValuesGroups");
                if (!groups) return;
                if (!groups->is_array()) ctx.fail(keyPath(path, "intGridValuesGroups"), "expected an array");
                std::set<std::string> taken;
                for (size_t i = 0; i < groups->size(); i++) {
                    const std::string groupPath = indexPath(keyPath(path, "intGridValuesGroups"), i);
                    const int64_t uid = getInt((*groups)[i], "uid", 0, ctx, groupPath);
                    const std::string name = ldtkIdentifier(getString((*groups)[i], "identifier", "", ctx, groupPath), "Group" + std::to_string(uid));
                    groupNames[uid] = ldtkUniqueName(name, "_", taken);
                }
            }

            // R70: each value keeps its number, identifier, colour and group; above 254 it is reported
            int readValues(const json& def, const std::string& path, ImportRuleAsset& asset) {
                const json* values = findKey(def, "intGridValues");
                int maxValue = 0;
                if (!values) return maxValue;
                if (!values->is_array()) ctx.fail(keyPath(path, "intGridValues"), "expected an array");
                std::set<std::string> taken;
                for (size_t i = 0; i < values->size(); i++) {
                    const std::string valuePath = indexPath(keyPath(path, "intGridValues"), i);
                    const json& entry = (*values)[i];
                    const int value = requireInt(entry, "value", 1, 1 << 30, ctx, valuePath);
                    const std::string identifier = getString(entry, "identifier", "", ctx, valuePath);
                    if (value > 254) {
                        note("value", asset.name + "." + (identifier.empty() ? std::to_string(value) : identifier), "its number " + std::to_string(value) + " is above 254, the most a Values layer holds");
                        continue;
                    }
                    ImportValueDef out;
                    out.value = value;
                    out.name = ldtkUniqueName(ldtkIdentifier(identifier, "Value" + std::to_string(value)), "_", taken);
                    out.color = normalizeColor(getString(entry, "color", "", ctx, valuePath));
                    const auto group = groupNames.find(getInt(entry, "groupUid", 0, ctx, valuePath));
                    if (group != groupNames.end()) out.group = group->second;
                    valueNames[value] = out.name;
                    maxValue = std::max(maxValue, value);
                    asset.values.push_back(std::move(out));
                }
                return maxValue;
            }

            ordered_json convertLayer(const json& ld, const std::string& path, ImportRuleAsset& asset, LdtkConvertedRules& out) {
                const int64_t layerUid = getInt(ld, "uid", 0, ctx, path);
                const std::string layerName = getString(ld, "identifier", "Layer", ctx, path);
                const json* tilesetUid = findKey(ld, "tilesetDefUid");
                if (!tilesetUid) tilesetUid = findKey(ld, "autoTilesetDefUid");
                int tileset = -1;
                if (tilesetUid) {
                    const auto found = tilesetIndices.find(asInt(*tilesetUid, ctx, keyPath(path, "tilesetDefUid")));
                    if (found != tilesetIndices.end()) tileset = found->second;
                }
                asset.layerTilesets.push_back(tileset);
                if (findKey(ld, "autoTilesKilledByOtherLayerUid")) {
                    note("killed_tiles", layerName, "LDtk's tiles hidden by another layer are not imported: a tile painted on a Rule layer hides its generated tiles instead (R26)");
                }

                exact = !findKey(ld, "autoTilesKilledByOtherLayerUid");
                ordered_json layer;
                layer["name"] = layerName;
                layer["tileset"] = nullptr;
                layer["groups"] = ordered_json::array();
                const json* groups = findKey(ld, "autoRuleGroups");
                if (!groups) return layer;
                if (!groups->is_array()) ctx.fail(keyPath(path, "autoRuleGroups"), "expected an array");
                std::set<std::string> taken;
                for (size_t g = 0; g < groups->size(); g++) {
                    const json& group = (*groups)[g];
                    const std::string groupPath = indexPath(keyPath(path, "autoRuleGroups"), g);
                    if (!group.is_object()) ctx.fail(groupPath, "expected a rule group");
                    const int64_t uid = getInt(group, "uid", 0, ctx, groupPath);
                    const std::string name = ldtkUniqueName(getString(group, "name", "Group", ctx, groupPath), " ", taken);
                    out.groupNames[layerUid][uid] = name;
                    const std::string where = asset.name + "/" + layerName + "/" + name;
                    if (const json* biomes = findKey(group, "requiredBiomeValues"); biomes && biomes->is_array() && !biomes->empty()) {
                        note("biome", where, "its biome requirements are not imported: list the group in a Rule layer's enabled groups instead (R24)");
                        exact = false;
                    }

                    ordered_json outGroup;
                    outGroup["name"] = name;
                    if (!getBool(group, "active", true, ctx, groupPath)) outGroup["enabled"] = false;
                    if (getBool(group, "isOptional", false, ctx, groupPath)) outGroup["optional"] = true;
                    const std::string color = getString(group, "color", "", ctx, groupPath);
                    if (!color.empty()) outGroup["color"] = normalizeColor(color);
                    outGroup["rules"] = ordered_json::array();
                    if (const json* rules = findKey(group, "rules")) {
                        if (!rules->is_array()) ctx.fail(keyPath(groupPath, "rules"), "expected an array");
                        for (size_t r = 0; r < rules->size(); r++) {
                            ordered_json rule;
                            if (convertRule((*rules)[r], indexPath(keyPath(groupPath, "rules"), r), where, layerUid, ld, path, tileset, rule)) outGroup["rules"].push_back(std::move(rule));
                            else exact = false;
                        }
                    }
                    layer["groups"].push_back(std::move(outGroup));
                }
                if (!exact) asset.inexactLayers.push_back(layerName);
                return layer;
            }

            // A pattern code as a §6.2 token; "" (with the note made) when it has none
            std::string token(int64_t code, const std::string& where) {
                if (code == 0) return ".";
                if (code == kLdtkAnything) return "*";
                if (code == -kLdtkAnything) return "_";
                const int64_t magnitude = code < 0 ? -code : code;
                if (magnitude > 999) {
                    const int64_t group = magnitude / 1000 - 1;
                    const auto found = groupNames.find(group);
                    if (group == 0 || found == groupNames.end()) {
                        note("rule", where, group == 0 ? "its pattern tests for values in no group, which a group token cannot say" : "its pattern names the value group " + std::to_string(group) + ", which the layer does not define");
                        return std::string();
                    }
                    return (code < 0 ? "!#" : "#") + found->second;
                }
                const auto found = valueNames.find(magnitude);
                if (found == valueNames.end()) {
                    note("rule", where, "its pattern names the value " + std::to_string(magnitude) + ", which the table lacks");
                    return std::string();
                }
                return (code < 0 ? "!" : "") + found->second;
            }

            bool convertRule(const json& rule, const std::string& path, const std::string& groupWhere, int64_t layerUid, const json& ld, const std::string& layerPath, int tileset, ordered_json& out) {
                if (!rule.is_object()) ctx.fail(path, "expected a rule");
                const int64_t uid = getInt(rule, "uid", 0, ctx, path);
                const std::string where = groupWhere + "#" + std::to_string(uid);

                // the pattern, square, top row first in both formats
                const int64_t size = getInt(rule, "size", 1, ctx, path);
                const json* pattern = findKey(rule, "pattern");
                if (size < 1 || size > 9 || size % 2 == 0 || !pattern || !pattern->is_array() || static_cast<int64_t>(pattern->size()) != size * size) {
                    note("rule", where, "its pattern is not an odd square of side 9 or less");
                    return false;
                }
                std::vector<std::string> tokens;
                for (size_t i = 0; i < pattern->size(); i++) {
                    std::string t = token(asInt((*pattern)[i], ctx, indexPath(keyPath(path, "pattern"), i)), where);
                    if (t.empty()) return false;
                    tokens.push_back(std::move(t));
                }
                int64_t side = size;
                int64_t first = 0;   // the trimmed square's first row and column in the original
                while (side > 1) {
                    bool ignored = true;
                    for (int64_t k = 0; k < side && ignored; k++) {
                        const auto at = [&](int64_t row, int64_t col) { return tokens[static_cast<size_t>((first + row) * size + first + col)]; };
                        ignored = at(0, k) == "." && at(side - 1, k) == "." && at(k, 0) == "." && at(k, side - 1) == ".";
                    }
                    if (!ignored) break;
                    first++;
                    side -= 2;
                }
                ordered_json rows = ordered_json::array();
                for (int64_t row = 0; row < side; row++) {
                    std::string text;
                    for (int64_t col = 0; col < side; col++) {
                        if (col > 0) text += ' ';
                        text += tokens[static_cast<size_t>((first + row) * size + first + col)];
                    }
                    rows.push_back(std::move(text));
                }

                // the tiles: LDtk's alternatives, picked at random, or rectangles drawn whole
                if (tileset < 0) {
                    note("rule", where, "its layer has no tileset");
                    return false;
                }
                const TilesetData& data = plan.tilesets[static_cast<size_t>(tileset)].data;
                const int64_t tileCount = static_cast<int64_t>(data.tiles.size());
                const int columns = data.tiles.empty() ? 1 : data.tiles.back().atX + 1;
                const std::string mode = getString(rule, "tileMode", "Single", ctx, path);
                std::vector<std::vector<int64_t>> alternatives;
                if (const json* rects = findKey(rule, "tileRectsIds")) {
                    if (!rects->is_array()) ctx.fail(keyPath(path, "tileRectsIds"), "expected an array");
                    for (size_t a = 0; a < rects->size(); a++) {
                        const std::string altPath = indexPath(keyPath(path, "tileRectsIds"), a);
                        if (!(*rects)[a].is_array()) ctx.fail(altPath, "expected an array of tile ids");
                        std::vector<int64_t> ids;
                        for (size_t t = 0; t < (*rects)[a].size(); t++) ids.push_back(asInt((*rects)[a][t], ctx, altPath));
                        alternatives.push_back(std::move(ids));
                    }
                } else if (const json* ids = findKey(rule, "tileIds"); ids && ids->is_array()) {
                    // before LDtk 1.5: one list, every id an alternative (Single) or one rectangle (Stamp)
                    std::vector<int64_t> list;
                    for (size_t t = 0; t < ids->size(); t++) list.push_back(asInt((*ids)[t], ctx, keyPath(path, "tileIds")));
                    if (mode == "Stamp") alternatives.push_back(std::move(list));
                    else for (int64_t id : list) alternatives.push_back({id});
                }
                alternatives.erase(std::remove_if(alternatives.begin(), alternatives.end(), [](const std::vector<int64_t>& a) { return a.empty(); }), alternatives.end());
                if (alternatives.empty()) {
                    note("rule", where, "it has no tiles");
                    return false;
                }
                for (const std::vector<int64_t>& a : alternatives) {
                    for (int64_t id : a) {
                        if (id < 0 || id >= tileCount) {
                            note("rule", where, "its tile " + std::to_string(id) + " is not in the layer's tileset");
                            return false;
                        }
                    }
                }

                const int gridSize = boundedInt(ld, "gridSize", 16, 1, 65536, ctx, layerPath);
                const double tilePivotX = getDouble(ld, "tilePivotX", 0.0, ctx, layerPath);
                const double tilePivotY = getDouble(ld, "tilePivotY", 0.0, ctx, layerPath);
                ordered_json tiles = ordered_json::array();
                ordered_json stamps = ordered_json::array();
                double extraX = 0.0;
                double extraY = 0.0;
                bool unevenStamp = false;
                if (mode == "Stamp") {
                    bool firstStamp = true;
                    bool uneven = false;
                    for (const std::vector<int64_t>& a : alternatives) {
                        int64_t left = INT64_MAX, top = INT64_MAX, right = 0, bottom = 0;
                        for (int64_t id : a) {
                            left = std::min(left, id % columns);
                            right = std::max(right, id % columns);
                            top = std::min(top, id / columns);
                            bottom = std::max(bottom, id / columns);
                        }
                        const int64_t w = right - left + 1;
                        const int64_t h = bottom - top + 1;
                        ordered_json grid = ordered_json::array();
                        std::vector<std::vector<int64_t>> cells(static_cast<size_t>(h), std::vector<int64_t>(static_cast<size_t>(w), -1));
                        for (int64_t id : a) cells[static_cast<size_t>(id / columns - top)][static_cast<size_t>(id % columns - left)] = id;
                        for (const std::vector<int64_t>& row : cells) {
                            ordered_json r = ordered_json::array();
                            for (int64_t id : row) {
                                if (id < 0) r.push_back(nullptr);
                                else r.push_back(id);
                            }
                            grid.push_back(std::move(r));
                        }
                        // LDtk puts the stamp's point at (pivot * (size - 1) - tilePivot) cells from its
                        // top-left tile on the matched cell: the anchor is the tile there, the
                        // fraction a pixel offset
                        const double px = getDouble(rule, "pivotX", 0.0, ctx, path) * static_cast<double>(w - 1) - tilePivotX;
                        const double py = getDouble(rule, "pivotY", 0.0, ctx, path) * static_cast<double>(h - 1) - tilePivotY;
                        const int64_t ax = std::clamp<int64_t>(static_cast<int64_t>(std::floor(px)), 0, w - 1);
                        const int64_t ayTop = std::clamp<int64_t>(static_cast<int64_t>(std::floor(py)), 0, h - 1);
                        const double ex = -(px - static_cast<double>(ax)) * gridSize;
                        const double ey = (py - static_cast<double>(ayTop)) * gridSize;
                        if (firstStamp) {
                            extraX = ex;
                            extraY = ey;
                            firstStamp = false;
                        } else if (std::fabs(ex - extraX) > 1.0e-9 || std::fabs(ey - extraY) > 1.0e-9) {
                            uneven = true;
                        }
                        ordered_json stamp;
                        stamp["tiles"] = std::move(grid);
                        stamp["anchor"] = {ax, h - 1 - ayTop};
                        stamps.push_back(std::move(stamp));
                    }
                    unevenStamp = uneven;
                } else {
                    for (const std::vector<int64_t>& a : alternatives) {
                        if (a.size() > 1) {
                            note("rule", where, "an alternative of " + std::to_string(a.size()) + " tiles in Single mode stacks them in one cell, which a rule's tile does not");
                            return false;
                        }
                        tiles.push_back(a[0]);
                    }
                }

                // every and checker first: a checker LDtk evaluates differently is not converted
                ordered_json every;
                std::string checker;
                std::string everyProblem;
                if (!convertEvery(rule, path, every, checker, everyProblem)) {
                    note("rule", where, everyProblem);
                    return false;
                }

                // where the solver and LDtk can differ by design, the rule converts and is named
                std::vector<std::string> inexact;
                const bool stop = getBool(rule, "breakOnMatch", false, ctx, path);   // LDtk reads a missing breakOnMatch as false
                const bool flipX = getBool(rule, "flipX", false, ctx, path);
                const bool flipY = getBool(rule, "flipY", false, ctx, path);
                if (!stop && duplicateVariants(*pattern, size, flipX, flipY)) {
                    inexact.push_back("two of its mirrored patterns are the same: LDtk draws both, Tile Rules try a pattern once (R17)");
                }
                const int64_t tileXOffset = boundedInt(rule, "tileXOffset", 0, -(1 << 20), 1 << 20, ctx, path);
                const int64_t tileYOffset = boundedInt(rule, "tileYOffset", 0, -(1 << 20), 1 << 20, ctx, path);
                const int64_t minX = boundedInt(rule, "tileRandomXMin", 0, -(1 << 20), 1 << 20, ctx, path);
                const int64_t maxX = boundedInt(rule, "tileRandomXMax", 0, -(1 << 20), 1 << 20, ctx, path);
                const int64_t minY = boundedInt(rule, "tileRandomYMin", 0, -(1 << 20), 1 << 20, ctx, path);
                const int64_t maxY = boundedInt(rule, "tileRandomYMax", 0, -(1 << 20), 1 << 20, ctx, path);
                const bool jitter = minX != 0 || maxX != 0 || minY != 0 || maxY != 0;
                const double alpha = std::clamp(getDouble(rule, "alpha", 1.0, ctx, path), 0.0, 1.0);
                if (mode == "Stamp" && !stop && alpha >= 1.0 && tileXOffset == 0 && tileYOffset == 0 && !jitter && stampHasOpaqueTile(alternatives, tileset)) {
                    inexact.push_back("LDtk hides the rules below it at the matched cell under its opaque stamp tile; a Tile Rules stamp never covers a cell (R22)");
                }
                if (unevenStamp) inexact.push_back("its stamps' pivots fall at different fractions of a cell: the rule takes the first stamp's");
                const double offsetX = static_cast<double>(tileXOffset) + extraX;
                const double offsetY = -static_cast<double>(tileYOffset) + extraY;
                if (!ldtkWhole(offsetX) || !ldtkWhole(offsetY)) inexact.push_back("its stamp's pivot falls between pixels: the offset is rounded");
                const double chance = std::clamp(getDouble(rule, "chance", 1.0, ctx, path), 0.0, 1.0);
                const bool perlin = getBool(rule, "perlinActive", false, ctx, path);
                const bool picks = tiles.size() > 1 || stamps.size() > 1;

                // keys in the order tilerules::write uses
                out["id"] = uid;
                out["salt"] = ldtkRuleSalt(layerUid, uid);
                if (!getBool(rule, "active", true, ctx, path)) out["enabled"] = false;
                out["pattern"] = std::move(rows);
                if (!stop) out["stop"] = false;
                if (flipX || flipY) out["mirror"] = flipX && flipY ? "xy" : flipX ? "x" : "y";
                if (mode == "Stamp") out["stamps"] = std::move(stamps);
                else out["tiles"] = std::move(tiles);
                if (chance < 1.0) out["chance"] = chance;
                if (!every.is_null()) out["every"] = std::move(every);
                if (!checker.empty()) out["checker"] = checker;
                if (std::lround(offsetX) != 0 || std::lround(offsetY) != 0) out["offset"] = {std::lround(offsetX), std::lround(offsetY)};
                if (jitter) out["jitter"] = {{"x", {minX, maxX}}, {"y", {-maxY, -minY}}};
                if (perlin) {
                    // LDtk's scale is a frequency; Tile Rules' the cells per lattice step
                    const double scale = getDouble(rule, "perlinScale", 0.2, ctx, path);
                    ordered_json noise;
                    noise["scale"] = std::clamp<long>(scale > 0.0 ? std::lround(1.0 / scale) : 1, 1, 1 << 16);
                    noise["octaves"] = std::clamp<int64_t>(getInt(rule, "perlinOctaves", 2, ctx, path), 1, 4);
                    noise["seed"] = static_cast<uint32_t>(getInt(rule, "perlinSeed", 0, ctx, path) & 0xFFFFFFFF);
                    noise["coverage"] = 0.5;
                    out["noise"] = std::move(noise);
                    noiseRules++;
                }
                if (alpha < 1.0) out["alpha"] = alpha;
                const json* outside = findKey(rule, "outOfBoundsValue");
                if (!outside) {
                    out["outside"] = "fail";
                } else {
                    const int64_t value = asInt(*outside, ctx, keyPath(path, "outOfBoundsValue"));
                    const auto name = valueNames.find(value);
                    // LDtk drops an out-of-bounds value its layer lost, which reads as null
                    out["outside"] = value == 0 ? std::string("empty") : name != valueNames.end() ? name->second : std::string("fail");
                }

                if (chance < 1.0 || picks || jitter) randomRules++;
                for (const std::string& reason : inexact) note("rule_inexact", where, reason);
                exact = exact && inexact.empty() && chance >= 1.0 && !picks && !jitter && !perlin;
                maxId = std::max(maxId, uid);
                return true;
            }

            // LDtk tries the base pattern, then X, Y and XY mirrored ones, and draws every match of
            // a rule without break-on-match even when two mirrors are the same pattern
            static bool duplicateVariants(const json& pattern, int64_t size, bool flipX, bool flipY) {
                std::vector<std::vector<int64_t>> variants;
                for (int code = 0; code < 4; code++) {
                    if (((code & 1) && !flipX) || ((code & 2) && !flipY)) continue;
                    std::vector<int64_t> cells(static_cast<size_t>(size * size));
                    for (int64_t row = 0; row < size; row++) {
                        for (int64_t col = 0; col < size; col++) {
                            const int64_t r = (code & 2) ? size - 1 - row : row;
                            const int64_t c = (code & 1) ? size - 1 - col : col;
                            const json& v = pattern[static_cast<size_t>(r * size + c)];
                            cells[static_cast<size_t>(row * size + col)] = v.is_number_integer() ? v.get<int64_t>() : 0;
                        }
                    }
                    if (std::find(variants.begin(), variants.end(), cells) != variants.end()) return true;
                    variants.push_back(std::move(cells));
                }
                return false;
            }

            bool stampHasOpaqueTile(const std::vector<std::vector<int64_t>>& alternatives, int tileset) const {
                const std::vector<int32_t>& opaque = plan.tilesets[static_cast<size_t>(tileset)].opaqueTiles;
                for (const std::vector<int64_t>& a : alternatives) {
                    for (int64_t id : a) {
                        if (std::binary_search(opaque.begin(), opaque.end(), static_cast<int32_t>(id))) return true;
                    }
                }
                return false;
            }

            // LDtk's modulo test, (row - yOffset) % yModulo == 0 on rows counted down, is
            // (y - offset_y) floor-mod every.y == 0 with offset_y = -1 - yOffset on y-up rows.
            // LDtk's checkers ignore one offset and test (row + block % 2) on the other axis, the
            // block counted on rows that run down; the solver shifts by its own block parity on
            // y-up rows. The two agree exactly when the shifted axis's modulo is 2 and the other
            // axis's offset lies inside its modulo; any other checker is not converted
            bool convertEvery(const json& rule, const std::string& path, ordered_json& every, std::string& checkerName, std::string& problem) {
                const int64_t xm = std::max(1, boundedInt(rule, "xModulo", 1, 0, 1 << 16, ctx, path));
                const int64_t ym = std::max(1, boundedInt(rule, "yModulo", 1, 0, 1 << 16, ctx, path));
                const int64_t xOffset = boundedInt(rule, "xOffset", 0, -(1 << 20), 1 << 20, ctx, path);
                const int64_t yOffset = boundedInt(rule, "yOffset", 0, -(1 << 20), 1 << 20, ctx, path);
                std::string checker = getString(rule, "checker", "None", ctx, path);
                // LDtk's own tidy step on save
                if (xm == 1 && ym == 1) checker = "None";
                if (xm == 1 && checker == "Horizontal") checker = ym > 1 ? "Vertical" : "None";
                if (ym == 1 && checker == "Vertical") checker = xm > 1 ? "Horizontal" : "None";
                if (xm == 1 && ym == 1) return true;

                int64_t offsetX = ldtkFloorMod(xOffset, xm);
                int64_t offsetY = ldtkFloorMod(-1 - yOffset, ym);
                if (checker == "Vertical") {
                    if (ym != 2 || xOffset < 0 || xOffset >= xm) {
                        problem = "its vertical checker (y modulo " + std::to_string(ym) + ", x offset " + std::to_string(xOffset) +
                                  ") has no exact Tile Rules form: only a y modulo of 2 with an x offset below the x modulo converts";
                        return false;
                    }
                    offsetY = 1;
                    checkerName = "columns";
                } else if (checker == "Horizontal") {
                    if (xm != 2 || yOffset < 0 || yOffset >= ym) {
                        problem = "its horizontal checker (x modulo " + std::to_string(xm) + ", y offset " + std::to_string(yOffset) +
                                  ") has no exact Tile Rules form: only an x modulo of 2 with a y offset below the y modulo converts";
                        return false;
                    }
                    offsetX = 1;
                    checkerName = "rows";
                }
                every["x"] = xm;
                every["y"] = ym;
                if (offsetX != 0) every["offset_x"] = offsetX;
                if (offsetY != 0) every["offset_y"] = offsetY;
                return true;
            }
        };

    }

    std::string ldtkIdentifier(const std::string& text, const std::string& fallback) {
        std::string out;
        for (char c : text) out += std::isalnum(static_cast<unsigned char>(c)) || c == '_' ? c : '_';
        if (out.find_first_not_of('_') == std::string::npos) return fallback;
        if (std::isdigit(static_cast<unsigned char>(out[0]))) out = "_" + out;
        // the words `outside` reads (extend, empty, fail) are not names
        if (out == "extend" || out == "empty" || out == "fail") out += "_";
        return out;
    }

    LdtkConvertedRules convertLdtkRules(const json& intGridDef, const std::string& path, const std::vector<LdtkRuleLayerSource>& ruleLayers,
                                        const std::map<int64_t, int>& tilesetIndices, ImportPlan& plan, const SourceContext& ctx) {
        LdtkRuleConverter converter(tilesetIndices, plan, ctx);
        return converter.run(intGridDef, path, ruleLayers);
    }

}
