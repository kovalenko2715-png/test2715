// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

#include "tilemap/TileRulesWindowLogic.h"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <set>
#include <utility>

namespace jasperengine::editor::tilemap::ruleswindow {

    namespace {

        // the index after `key` in `field` ("layers[" -> 2 in "layers[2].groups"); -1 when absent
        int trwIndexAfter(const std::string& field, const std::string& key, size_t from, size_t* end) {
            const size_t at = field.find(key, from);
            if (at == std::string::npos) return -1;
            const size_t start = at + key.size();
            size_t stop = start;
            while (stop < field.size() && std::isdigit((unsigned char)field[stop])) stop++;
            if (stop == start || stop >= field.size() || field[stop] != ']') return -1;
            if (end) *end = stop;
            return std::atoi(field.substr(start, stop - start).c_str());
        }

        std::string trwPlural(uint64_t count, const char* one, const char* many) {
            return std::to_string(count) + " " + (count == 1 ? one : many);
        }

        void trwRemapRule(TileRule& rule, const std::map<int, int>& values) {
            for (TilePatternCell& cell : rule.pattern.cells) {
                if (cell.kind != TilePatternKind::Value && cell.kind != TilePatternKind::NotValue) continue;
                const auto found = values.find(cell.value);
                if (found != values.end()) cell.value = found->second;
            }
            if (rule.outside.mode == TileOutside::Mode::Value) {
                const auto found = values.find(rule.outside.value);
                if (found != values.end()) rule.outside.value = found->second;
            }
        }

        void trwNoteValues(const TileRulesData& data, const TileRule& rule, std::map<int, std::string>& names) {
            const auto note = [&](int value) {
                if (const TileValueDef* def = data.findValue(value)) names[value] = def->name;
            };
            for (const TilePatternCell& cell : rule.pattern.cells) {
                if (cell.kind == TilePatternKind::Value || cell.kind == TilePatternKind::NotValue) note(cell.value);
            }
            if (rule.outside.mode == TileOutside::Mode::Value) note(rule.outside.value);
        }

    }

    int patternGridSide(const TilePattern& pattern) {
        return std::min(pattern.side + 2, MAX_TILE_PATTERN_SIDE);
    }

    TilePatternCell patternGridCell(const TilePattern& pattern, int gridSide, int row, int column) {
        const int offset = (gridSide - pattern.side) / 2;
        const int r = row - offset, c = column - offset;
        if (r < 0 || c < 0 || r >= pattern.side || c >= pattern.side || pattern.cells.size() != (size_t)(pattern.side * pattern.side)) return TilePatternCell();
        return pattern.at(r, c);
    }

    bool setPatternGridCell(TilePattern& pattern, int gridSide, int row, int column, const TilePatternCell& cell) {
        if (gridSide < 1 || gridSide > MAX_TILE_PATTERN_SIDE || gridSide % 2 == 0 || row < 0 || column < 0 || row >= gridSide || column >= gridSide) return false;
        const int side = std::max(gridSide, pattern.side);
        TilePattern grown;
        grown.side = side;
        grown.cells.assign((size_t)(side * side), TilePatternCell());
        const int inner = (side - pattern.side) / 2;
        for (int r = 0; r < pattern.side; r++) {
            for (int c = 0; c < pattern.side; c++) grown.cells[(size_t)((r + inner) * side + c + inner)] = pattern.at(r, c);
        }
        const int outer = (side - gridSide) / 2;
        grown.cells[(size_t)((row + outer) * side + column + outer)] = cell;
        grown.trim();
        pattern = std::move(grown);
        return true;
    }

    TilePatternCell requirementOf(const PaletteChoice& choice) {
        TilePatternCell cell;
        switch (choice.kind) {
            case PaletteChoice::Kind::Value:
                cell.kind = TilePatternKind::Value;
                cell.value = choice.value;
                break;
            case PaletteChoice::Kind::Group:
                cell.kind = TilePatternKind::Group;
                cell.group = choice.group;
                break;
            case PaletteChoice::Kind::Any: cell.kind = TilePatternKind::Any; break;
            case PaletteChoice::Kind::Empty: cell.kind = TilePatternKind::Empty; break;
        }
        return cell;
    }

    TilePatternCell clickedPatternCell(const TilePatternCell& current, const PaletteChoice& choice, bool rightButton) {
        if (rightButton) return TilePatternCell();
        const TilePatternCell wanted = requirementOf(choice);
        TilePatternCell flipped = wanted;
        switch (wanted.kind) {
            case TilePatternKind::Value: flipped.kind = TilePatternKind::NotValue; break;
            case TilePatternKind::Group: flipped.kind = TilePatternKind::NotGroup; break;
            case TilePatternKind::Any: flipped.kind = TilePatternKind::Empty; break;
            case TilePatternKind::Empty: flipped.kind = TilePatternKind::Any; break;
            default: break;
        }
        if (current == wanted) return flipped;
        return wanted;
    }

    bool parseHexColor(const std::string& text, uint8_t rgb[3]) {
        if (text.size() < 7 || text[0] != '#') return false;
        for (size_t i = 1; i < 7; i++) {
            if (!std::isxdigit((unsigned char)text[i])) return false;
        }
        for (int c = 0; c < 3; c++) rgb[c] = (uint8_t)std::strtol(text.substr((size_t)(1 + c * 2), 2).c_str(), nullptr, 16);
        return true;
    }

    std::vector<ThumbnailCell> patternThumbnail(const TileRulesData& data, const TilePattern& pattern) {
        std::vector<ThumbnailCell> out(pattern.cells.size());
        const auto paint = [](ThumbnailCell& cell, uint8_t r, uint8_t g, uint8_t b) {
            cell.rgba[0] = r;
            cell.rgba[1] = g;
            cell.rgba[2] = b;
            cell.rgba[3] = 255;
        };
        const auto paintHex = [&](ThumbnailCell& cell, const std::string& hex) {
            uint8_t rgb[3] = {200, 200, 200};
            parseHexColor(hex, rgb);
            paint(cell, rgb[0], rgb[1], rgb[2]);
        };
        const auto groupColor = [&](const std::string& group) {
            for (const TileValueDef& def : data.values) {
                if (def.group == group) return def.color;
            }
            return std::string("#ff00ff");
        };
        for (size_t i = 0; i < pattern.cells.size(); i++) {
            const TilePatternCell& cell = pattern.cells[i];
            ThumbnailCell& thumb = out[i];
            switch (cell.kind) {
                case TilePatternKind::Ignore: break;
                case TilePatternKind::Value:
                case TilePatternKind::NotValue: {
                    const TileValueDef* def = data.findValue(cell.value);
                    paintHex(thumb, def ? def->color : std::string("#ff00ff"));
                    thumb.negated = cell.kind == TilePatternKind::NotValue;
                    break;
                }
                case TilePatternKind::Group:
                case TilePatternKind::NotGroup:
                    paintHex(thumb, groupColor(cell.group));
                    thumb.negated = cell.kind == TilePatternKind::NotGroup;
                    break;
                case TilePatternKind::Any: paint(thumb, 200, 200, 200); break;
                case TilePatternKind::Empty: paint(thumb, 24, 24, 28); break;
            }
        }
        return out;
    }

    int32_t thumbnailTile(const TileRule& rule) {
        for (const TileRuleTile& tile : rule.tiles) {
            if (tile.tile.id >= 0) return tile.tile.id;
        }
        for (const TileRuleStamp& stamp : rule.stamps) {
            if (stamp.tiles.size() != (size_t)(stamp.width * stamp.height)) continue;
            if (stamp.anchorX >= 0 && stamp.anchorX < stamp.width && stamp.anchorY >= 0 && stamp.anchorY < stamp.height && stamp.at(stamp.anchorX, stamp.anchorY).id >= 0)
                return stamp.at(stamp.anchorX, stamp.anchorY).id;
            for (const TileRef& ref : stamp.tiles) {
                if (ref.id >= 0) return ref.id;
            }
        }
        return NO_TILE;
    }

    bool moveValue(TileRulesData& data, size_t from, size_t to) {
        if (from >= data.values.size() || to >= data.values.size()) return false;
        TileValueDef moved = data.values[from];
        data.values.erase(data.values.begin() + (std::ptrdiff_t)from);
        data.values.insert(data.values.begin() + (std::ptrdiff_t)to, std::move(moved));
        return true;
    }

    bool moveGroup(TileRulesData& data, int layer, size_t from, size_t to) {
        if (layer < 0 || (size_t)layer >= data.layers.size()) return false;
        std::vector<TileRuleGroup>& groups = data.layers[(size_t)layer].groups;
        if (from >= groups.size() || to >= groups.size()) return false;
        TileRuleGroup moved = std::move(groups[from]);
        groups.erase(groups.begin() + (std::ptrdiff_t)from);
        groups.insert(groups.begin() + (std::ptrdiff_t)to, std::move(moved));
        return true;
    }

    bool moveRule(TileRulesData& data, int ruleId, int toGroup, size_t toIndex) {
        int layer = -1, group = -1, index = -1;
        if (!data.findRule(ruleId, &layer, &group, &index)) return false;
        std::vector<TileRuleGroup>& groups = data.layers[(size_t)layer].groups;
        if (toGroup < 0 || (size_t)toGroup >= groups.size()) return false;
        TileRule moved = std::move(groups[(size_t)group].rules[(size_t)index]);
        groups[(size_t)group].rules.erase(groups[(size_t)group].rules.begin() + index);
        std::vector<TileRule>& target = groups[(size_t)toGroup].rules;
        target.insert(target.begin() + (std::ptrdiff_t)std::min(toIndex, target.size()), std::move(moved));
        return true;
    }

    RulesClipboard copyRules(const TileRulesData& data, const std::vector<int>& ids) {
        RulesClipboard clipboard;
        const std::set<int> wanted(ids.begin(), ids.end());
        for (const TileRuleLayer& layer : data.layers) {
            for (const TileRuleGroup& group : layer.groups) {
                for (const TileRule& rule : group.rules) {
                    if (!wanted.count(rule.id)) continue;
                    clipboard.rules.push_back(rule);
                    trwNoteValues(data, rule, clipboard.valueNames);
                }
            }
        }
        return clipboard;
    }

    RulesClipboard copyGroup(const TileRulesData& data, int layer, int group) {
        RulesClipboard clipboard;
        if (layer < 0 || (size_t)layer >= data.layers.size() || group < 0 || (size_t)group >= data.layers[(size_t)layer].groups.size()) return clipboard;
        clipboard.isGroup = true;
        clipboard.group = data.layers[(size_t)layer].groups[(size_t)group];
        for (const TileRule& rule : clipboard.group.rules) trwNoteValues(data, rule, clipboard.valueNames);
        return clipboard;
    }

    bool pasteClipboard(TileRulesData& data, const RulesClipboard& clipboard, int layer, int group, int afterIndex, const SaltSource& salt,
                        std::vector<int>& pasted, std::string& error) {
        pasted.clear();
        if (clipboard.empty()) {
            error = "Nothing to paste: copy a rule or a group first";
            return false;
        }
        if (layer < 0 || (size_t)layer >= data.layers.size()) {
            error = "Select a rule layer to paste into";
            return false;
        }
        std::map<int, int> values;
        for (const auto& [number, name] : clipboard.valueNames) {
            const int mapped = data.findValueByName(name);
            if (mapped == 0) {
                error = "The value \"" + name + "\" is not in this asset's table: add it, then paste again";
                return false;
            }
            values[number] = mapped;
        }
        TileRulesData next = data;
        std::vector<TileRuleGroup>& groups = next.layers[(size_t)layer].groups;
        const std::vector<TileRule>& source = clipboard.isGroup ? clipboard.group.rules : clipboard.rules;
        int target = group;
        size_t insertAt = 0;
        if (clipboard.isGroup) {
            target = std::clamp(group + 1, 0, (int)groups.size());
            TileRuleGroup copy = clipboard.group;
            copy.rules.clear();
            copy.name = uniqueName(clipboard.group.name, [&](const std::string& name) {
                return std::any_of(groups.begin(), groups.end(), [&](const TileRuleGroup& g) { return g.name == name; });
            });
            groups.insert(groups.begin() + target, std::move(copy));
        } else {
            if (group < 0 || (size_t)group >= groups.size()) {
                error = "Select a group to paste the rules into";
                return false;
            }
            const size_t count = groups[(size_t)group].rules.size();
            insertAt = afterIndex < 0 ? count : std::min((size_t)afterIndex + 1, count);
        }
        for (const TileRule& rule : source) {
            TileRule* made = next.addRule(layer, target, salt());
            if (!made) {
                error = "The group to paste into does not exist";
                return false;
            }
            const int id = made->id;
            const uint32_t newSalt = made->salt;
            *made = rule;
            made->id = id;
            made->salt = newSalt;
            trwRemapRule(*made, values);
            pasted.push_back(id);
        }
        if (!clipboard.isGroup) {
            std::vector<TileRule>& rules = next.layers[(size_t)layer].groups[(size_t)target].rules;
            const size_t start = rules.size() - source.size();
            std::rotate(rules.begin() + (std::ptrdiff_t)insertAt, rules.begin() + (std::ptrdiff_t)start, rules.end());
        }
        data = std::move(next);
        return true;
    }

    std::string uniqueName(const std::string& base, const std::function<bool(const std::string&)>& taken) {
        if (!taken(base)) return base;
        for (int n = 2;; n++) {
            const std::string name = base + "_" + std::to_string(n);
            if (!taken(name)) return name;
        }
    }

    std::string identifierFrom(const std::string& text) {
        std::string out;
        for (char c : text) out += (std::isalnum((unsigned char)c) || c == '_') ? c : '_';
        if (out.empty()) return "Value";
        if (std::isdigit((unsigned char)out[0])) out = "_" + out;
        if (!tilerules::isIdentifier(out)) out += "_";
        return out;
    }

    ProblemPlace problemPlace(const TileRulesData& data, const std::string& field) {
        ProblemPlace place;
        size_t end = 0;
        if (field.rfind("values[", 0) == 0) {
            const int index = trwIndexAfter(field, "values[", 0, &end);
            if (index >= 0 && (size_t)index < data.values.size()) place.value = data.values[(size_t)index].value;
            return place;
        }
        const int layer = field.rfind("layers[", 0) == 0 ? trwIndexAfter(field, "layers[", 0, &end) : -1;
        if (layer < 0 || (size_t)layer >= data.layers.size()) return place;
        place.layer = layer;
        const int group = trwIndexAfter(field, ".groups[", end, &end);
        if (group < 0 || (size_t)group >= data.layers[(size_t)layer].groups.size()) return place;
        place.group = group;
        const int rule = trwIndexAfter(field, ".rules[", end, &end);
        const std::vector<TileRule>& rules = data.layers[(size_t)layer].groups[(size_t)group].rules;
        if (rule >= 0 && (size_t)rule < rules.size()) place.ruleId = rules[(size_t)rule].id;
        return place;
    }

    bool blocksWrite(const TilesetProblem& problem) {
        static const std::set<std::string> blocking = {"invalid_value", "duplicate_value", "invalid_name", "duplicate_name", "invalid_next_value",
                                                       "invalid_next_id", "unknown_value", "duplicate_id", "invalid_pattern"};
        return blocking.count(problem.kind) > 0;
    }

    const TilesetProblem* newBlockingProblem(const std::vector<TilesetProblem>& before, const std::vector<TilesetProblem>& after) {
        // by kind and message, not by path: a reorder moves the paths of problems it did not make
        std::map<std::pair<std::string, std::string>, int> seen;
        for (const TilesetProblem& problem : before) {
            if (blocksWrite(problem)) seen[{problem.kind, problem.message}]++;
        }
        for (const TilesetProblem& problem : after) {
            if (!blocksWrite(problem)) continue;
            int& left = seen[{problem.kind, problem.message}];
            if (left == 0) return &problem;
            left--;
        }
        return nullptr;
    }

    TileRuleStamp stampFromSheet(const std::function<int32_t(int column, int row)>& tileAt, int col0, int row0, int col1, int row1) {
        const int left = std::min(col0, col1), right = std::max(col0, col1);
        const int top = std::min(row0, row1), bottom = std::max(row0, row1);
        TileRuleStamp stamp;
        stamp.width = right - left + 1;
        stamp.height = bottom - top + 1;
        stamp.tiles.clear();
        for (int k = 0; k < stamp.height; k++) {
            for (int column = left; column <= right; column++) {
                TileRef ref;
                ref.id = tileAt(column, bottom - k);
                if (ref.id < 0) ref.id = NO_TILE;
                stamp.tiles.push_back(ref);
            }
        }
        stamp.anchorX = 0;
        stamp.anchorY = 0;
        return stamp;
    }

    std::string deleteMessage(TileRulesUse::Kind kind, const std::string& name, const TileRulesUseCount& use) {
        const std::string rules = trwPlural(use.rules, "rule", "rules");
        const std::string cells = trwPlural(use.cells, "cell", "cells");
        switch (kind) {
            case TileRulesUse::Kind::Value:
                return "The value \"" + name + "\" is used by " + rules + " and " + cells +
                       " in open scenes. Deleting it deletes those rules; its number is never given to another value. Delete it?";
            case TileRulesUse::Kind::Group:
                return "The group \"" + name + "\" holds " + rules + " and draws on " + cells + " in open scenes. Delete it and its rules?";
            case TileRulesUse::Kind::RuleLayer:
                return "The rule layer \"" + name + "\" holds " + rules + " and draws on " + cells + " in open scenes. Delete it and its rules?";
        }
        return {};
    }

    std::vector<int> ruleIdsByOrder(const TileRulesData& data, int layer, const std::vector<std::string>& enabledGroups) {
        std::vector<int> ids;
        if (layer < 0 || (size_t)layer >= data.layers.size()) return ids;
        for (const TileRuleGroup& group : data.layers[(size_t)layer].groups) {
            if (!group.enabled) continue;
            if (group.optional && std::find(enabledGroups.begin(), enabledGroups.end(), group.name) == enabledGroups.end()) continue;
            for (const TileRule& rule : group.rules) {
                if (rule.enabled && ids.size() < UINT16_MAX) ids.push_back(rule.id);
            }
        }
        return ids;
    }

    int previewSampleValue(const TileRulesData& data, int layer, int preferred) {
        if (preferred != 0 && data.findValue(preferred)) return preferred;
        if (layer >= 0 && (size_t)layer < data.layers.size()) {
            for (const TileRuleGroup& group : data.layers[(size_t)layer].groups) {
                for (const TileRule& rule : group.rules) {
                    if (rule.pattern.cells.size() != (size_t)(rule.pattern.side * rule.pattern.side)) continue;
                    const TilePatternCell& centre = rule.pattern.at(rule.pattern.side / 2, rule.pattern.side / 2);
                    if (centre.kind == TilePatternKind::Value && data.findValue(centre.value)) return centre.value;
                }
            }
        }
        return data.values.empty() ? 0 : data.values.front().value;
    }

}
