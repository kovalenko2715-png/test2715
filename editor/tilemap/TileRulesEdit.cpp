// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

#include "tilemap/TileRulesEdit.h"

#include "Project.h"
#include "Scene.h"
#include "component/TilemapLayerComponent.h"
#include "level/LevelLayout.h"
#include "subsystem/TilemapSystem.h"
#include "subsystem/TilemapValues.h"
#include "tilemap/TileRulesRefresh.h"
#include "tilemap/TileRuleSolver.h"
#include "tilemap/TileRulesPool.h"
#include "tilemap/TilemapComposite.h"
#include "util/FileUtils.h"
#include "util/ProjectFileWrites.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <map>
#include <memory>
#include <utility>

namespace jasperengine::editor::tilemap {

    namespace {

        // the preview's sample, top row first: '#' the value, '.' the outer value (or empty)
        constexpr const char* TRE_SAMPLE[10] = {
            "................",
            ".######....#....",
            ".######....#.##.",
            ".##..##....#.##.",
            ".##..##.........",
            ".######..#####..",
            ".######.........",
            "....##....#.....",
            "....##..#.#.#...",
            "................",
        };
        constexpr int TRE_SAMPLE_COLUMNS = 16;
        constexpr int TRE_SAMPLE_ROWS = 10;

        pixelart::PixelRgba treColor(const std::string& text, pixelart::PixelRgba fallback) {
            if (text.size() < 7 || text[0] != '#') return fallback;
            for (size_t i = 1; i < 7; i++) {
                if (!std::isxdigit((unsigned char)text[i])) return fallback;
            }
            const auto byte = [&](size_t at) { return (uint8_t)std::stoi(text.substr(at, 2), nullptr, 16); };
            return {byte(1), byte(3), byte(5), 255};
        }

        // R107's "only it belongs to the group": deleting the value deletes the group's meaning
        bool treOnlyMember(const TileRulesData& data, int value, const std::string& group) {
            if (group.empty()) return false;
            for (const TileValueDef& def : data.values) {
                if (def.group == group && def.value != value) return false;
            }
            return true;
        }

        bool treRuleUsesValue(const TileRulesData& data, const TileRule& rule, int value) {
            const TileValueDef* def = data.findValue(value);
            const bool ownsGroup = def && treOnlyMember(data, value, def->group);
            for (const TilePatternCell& cell : rule.pattern.cells) {
                if ((cell.kind == TilePatternKind::Value || cell.kind == TilePatternKind::NotValue) && cell.value == value) return true;
                if ((cell.kind == TilePatternKind::Group || cell.kind == TilePatternKind::NotGroup) && ownsGroup && cell.group == def->group) return true;
            }
            return rule.outside.mode == TileOutside::Mode::Value && rule.outside.value == value;
        }

    }

    std::string leastUsedColor(const std::vector<std::string>& used) {
        // R108: the one palette Levels take their colours from (levels::leastUsedColor), in "#rrggbb"
        std::vector<Vector4> colours;
        colours.reserve(used.size());
        for (const std::string& text : used) {
            const pixelart::PixelRgba c = treColor(text, {0, 0, 0, 0});
            if (c[3] != 0) colours.push_back(Vector4(c[0] / 255.0f, c[1] / 255.0f, c[2] / 255.0f, 1.0f));
        }
        const Vector4 colour = levels::leastUsedColor(colours);
        char hex[8];
        std::snprintf(hex, sizeof(hex), "#%02x%02x%02x", (unsigned)std::lround(std::clamp(colour.x, 0.0f, 1.0f) * 255.0f),
                      (unsigned)std::lround(std::clamp(colour.y, 0.0f, 1.0f) * 255.0f), (unsigned)std::lround(std::clamp(colour.z, 0.0f, 1.0f) * 255.0f));
        return hex;
    }

    std::string newValueColor(const TileRulesData& data) {
        std::vector<std::string> used;
        for (const TileValueDef& value : data.values) used.push_back(value.color);
        return leastUsedColor(used);
    }

    TileRulesData newTileRules(const std::string& name, const AssetRef& tileset) {
        TileRulesData data;
        data.name = name;
        TileValueDef* solid = data.addValue("Solid");
        solid->color = newValueColor(TileRulesData());
        solid->collision = TileValueCollision::Solid;
        TileRuleLayer layer;
        layer.name = "Main";
        layer.tileset = tileset;
        data.layers.push_back(std::move(layer));
        return data;
    }

    WriteFilesCmd::Item tileRulesFileItem(Project* project, const std::filesystem::path& absolute, const TileRulesData& data) {
        TileRulesData stamped = data;
        if (project) {
            const AssetDatabase& database = project->getAssetDatabase();
            for (TileRuleLayer& layer : stamped.layers) {
                if (layer.tileset.path.empty() || !layer.tileset.guid.isNull()) continue;
                const AssetDatabase::Resolution found = database.lookupPath(project->assetHintToProjectPath(layer.tileset.path, AssetPathBase::Assets));
                if (found.found()) layer.tileset.guid = found.guid;
            }
        }
        return WriteFilesCmd::Item{absolute, tilerules::write(stamped)};
    }

    bool writeTileRulesFile(Project* project, const std::filesystem::path& absolute, const TileRulesData& data, std::string& error, const std::string& stepName) {
        const auto assetPath = [project](const std::filesystem::path& path) {
            return project ? project->normalizeToAssetsRelative(path).generic_string() : path.generic_string();
        };
        // after the write, its undo and its redo: the open scenes re-solve at their next update (R106)
        const auto afterChange = [project, assetPath](const std::vector<std::filesystem::path>& changed) {
            ProjectFileWrites::filesWritten(project, changed);
            for (const std::filesystem::path& path : changed) {
                TileRulesPool::invalidate(assetPath(path));
                if (project) refreshTileRules(*project, assetPath(path));
            }
        };
        WriteFilesCmd::Item item = tileRulesFileItem(project, absolute, data);
        std::vector<TilesetProblem> problems;
        auto written = std::make_shared<TileRulesData>();
        // the pool holds what the file holds (the stamped GUIDs included)
        if (!tilerules::parse(item.content, *written, problems)) *written = data;
        if (!ProjectFileWrites::writeUndoable(project, {std::move(item)}, error, afterChange, nullptr, {}, false, stepName)) return false;
        TileRulesPool::set(assetPath(absolute), written);
        return true;
    }

    std::filesystem::path createTileRulesAsset(Project* project, const std::filesystem::path& directory, const std::filesystem::path& tilesetFile, std::string& error) {
        if (!project) {
            error = "no project";
            return {};
        }
        std::string stem = "New Tile Rules";
        AssetRef tileset;
        if (!tilesetFile.empty()) {
            stem = FileUtils::pathToUtf8(tilesetFile.stem());
            tileset = project->makeAssetRef(project->normalizeToAssetsRelative(tilesetFile).generic_string(), AssetPathBase::Assets);
        }
        std::filesystem::path target = directory / FileUtils::pathFromUtf8(stem + ".tilerules");
        std::error_code ec;
        for (int n = 2; std::filesystem::exists(target, ec); n++) target = directory / FileUtils::pathFromUtf8(stem + " " + std::to_string(n) + ".tilerules");
        if (!writeTileRulesFile(project, target, newTileRules(stem, tileset), error, "Create Tile Rules")) return {};
        return target;
    }

    size_t rulesUsing(const TileRulesData& data, const TileRulesUse& use) {
        size_t count = 0;
        const int layer = use.kind == TileRulesUse::Kind::Value ? -1 : data.findLayer(use.layer);
        for (size_t l = 0; l < data.layers.size(); l++) {
            if (use.kind != TileRulesUse::Kind::Value && (int)l != layer) continue;
            for (const TileRuleGroup& group : data.layers[l].groups) {
                if (use.kind == TileRulesUse::Kind::Group && group.name != use.group) continue;
                for (const TileRule& rule : group.rules) {
                    if (use.kind != TileRulesUse::Kind::Value || treRuleUsesValue(data, rule, use.value)) count++;
                }
            }
        }
        return count;
    }

    uint64_t sceneCellsUsing(Scene* scene, const std::string& assetPath, const TileRulesData& data, const TileRulesUse& use) {
        if (!scene) return 0;
        uint64_t count = 0;
        auto layers = scene->getComponentArray<TilemapLayerComponent>();
        for (size_t i = 0; i < layers->size(); i++) {
            const TilemapLayerComponent& layer = layers->getComponentFromIndex(i);
            if (layer.tileRules.empty() || TileRulesPool::pathOf(layer.tileRules) != assetPath) continue;
            if (use.kind == TileRulesUse::Kind::Value) {
                if (!tilemapvalues::isValuesLayer(layer)) continue;
                layer.cells.read().forEachUsed([&](CellCoord, uint32_t, uint8_t terrain) {
                    if (terrain == use.value) count++;
                });
                continue;
            }
            if (!tilemapvalues::isRuleLayer(layer) || layer.ruleLayer != use.layer) continue;
            const TileEntries* entries = TilemapSystem::drawnEntries(layer);
            if (!entries) continue;
            // a group: the orders its rules' entries carry on this layer
            std::vector<bool> ofGroup;
            if (use.kind == TileRulesUse::Kind::Group) {
                const int ruleLayer = data.findLayer(use.layer);
                if (ruleLayer < 0) continue;
                for (const TileRuleGroup& group : data.layers[(size_t)ruleLayer].groups) {
                    if (!group.enabled) continue;
                    if (group.optional && std::find(layer.enabledGroups.begin(), layer.enabledGroups.end(), group.name) == layer.enabledGroups.end()) continue;
                    for (const TileRule& rule : group.rules) {
                        if (rule.enabled) ofGroup.push_back(group.name == use.group);
                    }
                }
            }
            for (const auto& [coord, chunk] : entries->chunks()) {
                // entries are sorted by cell: a cell counts once
                int lastCell = -1;
                for (const TileEntry& entry : chunk.entries) {
                    if ((int)entry.cellIndex == lastCell) continue;
                    if (use.kind == TileRulesUse::Kind::Group && (entry.order >= ofGroup.size() || !ofGroup[entry.order])) continue;
                    lastCell = (int)entry.cellIndex;
                    count++;
                }
            }
        }
        return count;
    }

    uint64_t openSceneCellsUsing(Project* project, const std::string& assetPath, const TileRulesUse& use) {
        if (!project) return 0;
        const std::shared_ptr<const TileRulesRuntime> rules = TileRulesPool::get(assetPath);
        if (!rules || !rules->data) return 0;
        uint64_t count = 0;
        for (SceneProject* sceneProject : project->getScenesAndPrefabStages()) {
            if (sceneProject && sceneProject->scene) count += sceneCellsUsing(sceneProject->scene, assetPath, *rules->data, use);
        }
        return count;
    }

    TileRulesUseCount tileRulesUseCount(Project* project, const std::string& assetPath, const TileRulesData& data, const TileRulesUse& use) {
        TileRulesUseCount count;
        count.rules = rulesUsing(data, use);
        count.cells = openSceneCellsUsing(project, assetPath, use);
        return count;
    }

    bool removeTileRulesItem(TileRulesData& data, const TileRulesUse& use) {
        switch (use.kind) {
            case TileRulesUse::Kind::Value: {
                if (!data.findValue(use.value)) return false;
                std::vector<int> doomed;
                for (const TileRuleLayer& layer : data.layers) {
                    for (const TileRuleGroup& group : layer.groups) {
                        for (const TileRule& rule : group.rules) {
                            if (treRuleUsesValue(data, rule, use.value)) doomed.push_back(rule.id);
                        }
                    }
                }
                for (int id : doomed) data.removeRule(id);
                const std::string name = data.findValue(use.value)->name;
                for (TileRuleLayer& layer : data.layers) {
                    if (layer.outside.mode == TileOutside::Mode::Value && layer.outside.value == use.value) layer.outside = TileOutside{TileOutside::Mode::Extend, 0};
                    // a template made for the value can no longer be applied again
                    for (TileRuleGroup& group : layer.groups) {
                        if (group.templateRef.value == name) group.templateRef = TileRuleTemplateRef();
                        else if (group.templateRef.outer == name) group.templateRef.outer.clear();
                    }
                }
                return data.removeValue(use.value);
            }
            case TileRulesUse::Kind::Group: {
                const int layer = data.findLayer(use.layer);
                const int group = layer < 0 ? -1 : data.findGroup(layer, use.group);
                if (group < 0) return false;
                std::vector<TileRuleGroup>& groups = data.layers[(size_t)layer].groups;
                for (const TileRule& rule : groups[(size_t)group].rules) data.nextId = std::max(data.nextId, rule.id + 1);
                groups.erase(groups.begin() + group);
                return true;
            }
            case TileRulesUse::Kind::RuleLayer: {
                const int layer = data.findLayer(use.layer);
                if (layer < 0) return false;
                for (const TileRuleGroup& group : data.layers[(size_t)layer].groups) {
                    for (const TileRule& rule : group.rules) data.nextId = std::max(data.nextId, rule.id + 1);
                }
                data.layers.erase(data.layers.begin() + layer);
                return true;
            }
        }
        return false;
    }

    TileCells tileRulesSampleValues(int value, int outer) {
        TileCells cells;
        for (int row = 0; row < TRE_SAMPLE_ROWS; row++) {
            const int y = TRE_SAMPLE_ROWS - 1 - row;
            for (int x = 0; x < TRE_SAMPLE_COLUMNS; x++) {
                const int held = TRE_SAMPLE[row][x] == '#' ? value : outer;
                if (held > 0) cells.setTerrainValue(CellCoord{x, y}, (uint8_t)held);
            }
        }
        return cells;
    }

    CellRect tileRulesSampleRegion() {
        return CellRect{0, 0, TRE_SAMPLE_COLUMNS - 1, TRE_SAMPLE_ROWS - 1};
    }

    bool tileRulesPreviewImage(const TileRulesData& data, int layer, const TilesetRuntime& tileset, const TileCells& values, const CellRect& region,
                               TilesetPagePixels& pages, PixelImage& out, size_t& missing) {
        out = PixelImage();
        missing = 0;
        if (layer < 0 || (size_t)layer >= data.layers.size() || !tileset.data || region.isEmpty()) return false;
        std::vector<std::string> optional;
        for (const TileRuleGroup& group : data.layers[(size_t)layer].groups) {
            if (group.optional) optional.push_back(group.name);
        }
        tilerules::SolveContext ctx{data, layer, *tileset.data};
        ctx.enabledGroups = optional;
        ctx.opaque = tileset.opaque;
        std::vector<TileCellEntry> entries;
        if (!tilerules::solveEntries(values, ctx, region, entries)) return false;

        const int tileWidth = std::max(1, tileset.data->tileWidth), tileHeight = std::max(1, tileset.data->tileHeight);
        const int columns = (int)region.width(), rows = (int)region.height();
        PixelImage image(columns * tileWidth, rows * tileHeight);
        const pixelart::PixelRgba ground{28, 28, 32, 255};
        for (int row = 0; row < rows; row++) {
            for (int column = 0; column < columns; column++) {
                const int value = values.getTerrainValue(CellCoord{region.minX + column, region.maxY - row});
                pixelart::PixelRgba colour = ground;
                if (const TileValueDef* def = data.findValue(value)) {
                    const pixelart::PixelRgba tint = treColor(def->color, ground);
                    for (int c = 0; c < 3; c++) colour[(size_t)c] = (uint8_t)((ground[(size_t)c] * 3 + tint[(size_t)c] * 2) / 5);
                }
                for (int y = 0; y < tileHeight; y++) {
                    for (int x = 0; x < tileWidth; x++) image.set(column * tileWidth + x, row * tileHeight + y, colour);
                }
            }
        }

        // the cells top row first (further back on screen), each cell's entries bottom first
        std::map<std::pair<int32_t, int32_t>, std::vector<const TileEntry*>> byCell;
        for (const TileCellEntry& item : entries) byCell[{-item.cell.y, item.cell.x}].push_back(&item.entry);
        std::map<uint32_t, PixelImage> transformed;
        for (const auto& [key, list] : byCell) {
            const int32_t cellX = key.second, cellY = -key.first;
            for (auto it = list.rbegin(); it != list.rend(); ++it) {
                const TileEntry& entry = **it;
                const int32_t id = cellValueTile(entry.value);
                const TileRenderInfo* info = tileset.tile(id);
                const uint32_t imageKey = entry.value & (TILE_ID_MASK | TILE_TRANSFORM_MASK);
                auto cached = transformed.find(imageKey);
                if (cached == transformed.end()) {
                    PixelImage base;
                    if (!info || !tileImage(tileset, id, pages, base)) {
                        missing++;
                        continue;
                    }
                    cached = transformed.emplace(imageKey, transformTileImage(base, cellValueFlags(entry.value))).first;
                }
                const PixelImage& tile = cached->second;
                const int left = (cellX - region.minX) * tileWidth + info->offsetX + entry.offsetX;
                const int bottom = (cellY - region.minY) * tileHeight + info->offsetY + entry.offsetY;
                image.blendOver(tile, left, rows * tileHeight - (bottom + tile.height()), entry.alpha);
            }
        }
        out = scaleNearest(image, tileWidth <= 16 && tileHeight <= 16 ? 2 : 1);
        return true;
    }

}
