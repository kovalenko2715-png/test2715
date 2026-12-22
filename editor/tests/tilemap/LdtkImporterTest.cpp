// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

// The LDtk importer (docs/specs/S50-grid-tilemap.md AC8, R45, D11): Tiles, AutoLayer and IntGrid
// layers, external levels, the skipped items and malformed files. Goldens are hand-derived.
// S106's level-design view of the same files (docs/specs/S106-level-design.md AC16, AC17, AC21,
// R67 to R82): levels and world layouts, values, baked tiles, objects and fields, definitions,
// enums, rules as a Tile Rules document, and the report, on the fixtures gen_fixtures.py writes.

#include "ImportPlanDump.h"

#include "tilemap/import/LdtkImporter.h"

#include "tilemap/TileCells.h"
#include "tilemap/TileRuleSolver.h"
#include "tilemap/TileRules.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <map>
#include <random>
#include <set>
#include <string>
#include <tuple>
#include <vector>

namespace LdtkImporterTest_cpp {

using namespace jasperengine;
using namespace jasperengine::editor::tilemapimport;
using namespace jasperengine::editor::tilemapimport::testing;

namespace {

    ImportPlan parseLdtkFixture(const std::string& name) {
        ImportPlan plan;
        std::vector<ImportProblem> problems;
        const bool ok = parseLdtk(readFixture(name), name, fixtureReader(), plan, problems);
        EXPECT_TRUE(ok) << name << ": " << (problems.empty() ? std::string() : problems[0].field + ": " + problems[0].message);
        return plan;
    }

    ImportProblem ldtkFailure(const std::string& text) {
        ImportPlan plan;
        std::vector<ImportProblem> problems;
        const bool ok = parseLdtk(text, "bad.ldtk", FileReader(), plan, problems);
        EXPECT_FALSE(ok) << text;
        return problems.empty() ? ImportProblem() : problems[0];
    }

    std::string projectWithLevels(const std::string& levels, const std::string& defsExtra = "") {
        return R"({"defaultGridSize":16,"defs":{"layers":[],"tilesets":[)" + defsExtra + R"(]},"levels":)" + levels + "}";
    }

    std::string levelWith(const std::string& instance) {
        return R"([{"identifier":"L","worldX":0,"worldY":0,"pxWid":32,"pxHei":32,"layerInstances":[)" + instance + "]}]";
    }

    template<class T>
    const T& missing(const std::string& what) {
        ADD_FAILURE() << "missing " << what;
        static const T empty;
        return empty;
    }

    const ImportLevel& levelNamed(const ImportPlan& plan, const std::string& name) {
        for (const ImportLevel& l : plan.levels) {
            if (l.name == name) return l;
        }
        return missing<ImportLevel>("level " + name);
    }

    const ImportLevelLayer& layerNamed(const ImportLevel& level, const std::string& name) {
        for (const ImportLevelLayer& l : level.layers) {
            if (l.name == name) return l;
        }
        return missing<ImportLevelLayer>("layer " + level.name + "/" + name);
    }

    const ImportObject& objectWithId(const ImportLevelLayer& layer, const std::string& id) {
        for (const ImportObject& o : layer.objects) {
            if (o.sourceId == id) return o;
        }
        return missing<ImportObject>("object " + id);
    }

    const ImportField& fieldNamed(const std::vector<ImportField>& fields, const std::string& name) {
        for (const ImportField& f : fields) {
            if (f.name == name) return f;
        }
        return missing<ImportField>("field " + name);
    }

    const ImportFieldDef& fieldDefNamed(const std::vector<ImportFieldDef>& fields, const std::string& name) {
        for (const ImportFieldDef& f : fields) {
            if (f.name == name) return f;
        }
        return missing<ImportFieldDef>("field definition " + name);
    }

    const ImportNote* noteFor(const ImportPlan& plan, const std::string& kind, const std::string& name) {
        for (const ImportNote& n : plan.notImported) {
            if (n.kind == kind && n.name == name) return &n;
        }
        return nullptr;
    }

    // a copy: a missing key then reads as null instead of tripping the const operator[]'s assertion
    nlohmann::ordered_json ruleWithId(const nlohmann::ordered_json& doc, int64_t id) {
        for (const auto& layer : doc.at("layers")) {
            for (const auto& group : layer.at("groups")) {
                for (const auto& rule : group.at("rules")) {
                    if (rule.at("id") == id) return rule;
                }
            }
        }
        return missing<nlohmann::ordered_json>("rule " + std::to_string(id));
    }

    std::string withVersion(const std::string& version) {
        return R"({"jsonVersion":")" + version + R"(","defaultGridSize":16,"defs":{"layers":[],"tilesets":[]},"levels":[]})";
    }

    std::vector<std::string> ldtkFixtures() {
        return {"ldtk_levels.ldtk", "ldtk_gridvania.ldtk", "ldtk_linear_h.ldtk", "ldtk_linear_v.ldtk", "ldtk_multiworld.ldtk",
                "ldtk_rules_exact.ldtk", "ldtk_rules_features.ldtk", "project.ldtk", "external.ldtk"};
    }

    // ---- AC20: a rules import solves to LDtk's baked tiles

    struct BakedItem {
        uint32_t value = 0;
        int offsetX = 0;
        int offsetY = 0;
        int alpha = 255;
        bool operator<(const BakedItem& o) const { return std::tie(value, offsetX, offsetY, alpha) < std::tie(o.value, o.offsetX, o.offsetY, o.alpha); }
        bool operator==(const BakedItem& o) const { return value == o.value && offsetX == o.offsetX && offsetY == o.offsetY && alpha == o.alpha; }
    };

    std::string bakedText(const std::vector<BakedItem>& items) {
        std::string text;
        for (const BakedItem& i : items) {
            text += " " + std::to_string(cellValueTile(i.value)) + (i.value & TILE_FLIP_X ? "x" : "") + (i.value & TILE_FLIP_Y ? "y" : "") + "@" +
                    std::to_string(i.offsetX) + "," + std::to_string(i.offsetY) + "a" + std::to_string(i.alpha);
        }
        return text;
    }

    // Solves one imported Rules layer with tilerules::solve and compares it with the layer's baked
    // tiles: per cell the same entries (tile, flips, offset, alpha), and every two entries that
    // overlap in the same order. Entries that do not overlap draw the same in any order (a
    // stamp's tiles: LDtk lists them in its id order, the solver bottom row first). Returns false
    // when the layer cannot be solved here (no rule layer, values or tileset)
    bool solvesToBakedTiles(const ImportPlan& plan, const ImportLevel& level, const ImportLevelLayer& layer, std::vector<std::string>& mismatches) {
        if (layer.kind != ImportLayerKind::Rules || layer.ruleAsset < 0 || layer.ruleLayer.empty() || layer.valueSource < 0 || layer.tileset < 0) return false;
        const ImportRuleAsset& asset = plan.ruleAssets[static_cast<size_t>(layer.ruleAsset)];
        TileRulesData data;
        std::vector<TilesetProblem> problems;
        if (!tilerules::parse(asset.document.dump(), data, problems)) {
            mismatches.push_back(level.name + "/" + layer.name + ": the document does not parse");
            return true;
        }
        const ImportLevelLayer& values = level.layers[static_cast<size_t>(layer.valueSource)];
        TileCells cells;
        for (const ImportValueCell& v : values.values) cells.setTerrainValue(CellCoord{v.x, v.y}, v.value);
        const ImportTileset& tileset = plan.tilesets[static_cast<size_t>(layer.tileset)];
        std::vector<uint8_t> opaque(tileset.data.tiles.size(), 0);
        for (int32_t id : tileset.opaqueTiles) {
            if (id >= 0 && static_cast<size_t>(id) < opaque.size()) opaque[static_cast<size_t>(id)] = 1;
        }
        tilerules::SolveContext ctx{data, data.findLayer(layer.ruleLayer), tileset.data};
        ctx.seed = layer.seed;
        ctx.enabledGroups = layer.enabledGroups;
        ctx.opaque = opaque;
        ctx.bounded = true;
        ctx.bounds = CellRect{0, -values.height, values.width - 1, -1};
        std::vector<TileCellEntry> out;
        if (!tilerules::solveEntries(cells, ctx, ctx.bounds, out)) {
            mismatches.push_back(level.name + "/" + layer.name + ": the solve failed");
            return true;
        }

        // both bottom first: LDtk's list is in draw order; the solver's higher order draws first
        std::map<std::pair<int, int>, std::vector<BakedItem>> expected, actual;
        for (const ImportBakedTile& t : layer.baked) expected[{t.x, t.y}].push_back({t.value, t.offsetX, t.offsetY, t.alpha});
        std::map<std::pair<int, int>, std::vector<std::pair<int, BakedItem>>> solved;
        for (const TileCellEntry& e : out) solved[{e.cell.x, e.cell.y}].push_back({e.entry.order, {e.entry.value, e.entry.offsetX, e.entry.offsetY, e.entry.alpha}});
        for (auto& [cell, list] : solved) {
            std::stable_sort(list.begin(), list.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
            for (const auto& item : list) actual[cell].push_back(item.second);
        }
        std::set<std::pair<int, int>> keys;
        for (const auto& [cell, list] : expected) keys.insert(cell);
        for (const auto& [cell, list] : actual) keys.insert(cell);
        const int tw = tileset.data.tileWidth;
        const int th = tileset.data.tileHeight;
        for (const std::pair<int, int>& cell : keys) {
            const std::vector<BakedItem> e = expected[cell];
            const std::vector<BakedItem> a = actual[cell];
            std::vector<BakedItem> es = e, as = a;
            std::sort(es.begin(), es.end());
            std::sort(as.begin(), as.end());
            bool same = es == as;
            for (size_t i = 0; same && i < e.size(); i++) {
                for (size_t j = i + 1; same && j < e.size(); j++) {
                    if (e[i] == e[j] || std::abs(e[i].offsetX - e[j].offsetX) >= tw || std::abs(e[i].offsetY - e[j].offsetY) >= th) continue;
                    const auto ai = std::find(a.begin(), a.end(), e[i]) - a.begin();
                    const auto aj = std::find(a.begin(), a.end(), e[j]) - a.begin();
                    const auto ei = std::find(e.begin(), e.end(), e[i]) - e.begin();
                    const auto ej = std::find(e.begin(), e.end(), e[j]) - e.begin();
                    same = (ei < ej) == (ai < aj);
                }
            }
            if (!same) {
                mismatches.push_back(level.name + "/" + layer.name + " (" + std::to_string(cell.first) + ", " + std::to_string(cell.second) + "): LDtk" + bakedText(e) +
                                     " | solver" + bakedText(a));
            }
        }
        return true;
    }

}

TEST(LdtkImporterTest, TilesAutoLayerAndIntGridEqualGolden) {
    const ImportPlan plan = parseLdtkFixture("project.ldtk");
    const nlohmann::json actual = planJson(plan);
    const nlohmann::json expected = goldenJson("project.expected.json");
    EXPECT_EQ(actual, expected) << actual.dump(1);
    EXPECT_EQ(plan.format, "ldtk");
    ASSERT_EQ(plan.grids.size(), 1u);
    EXPECT_EQ(plan.grids[0].name, "Level_0");
}

TEST(LdtkImporterTest, ExternalLevelsEqualGolden) {
    const ImportPlan plan = parseLdtkFixture("external.ldtk");
    const nlohmann::json actual = planJson(plan);
    const nlohmann::json expected = goldenJson("external_ldtk.expected.json");
    EXPECT_EQ(actual, expected) << actual.dump(1);
}

TEST(LdtkImporterTest, TileIdsComeFromSrcPositions) {
    const std::string tileset = R"({"uid":1,"identifier":"T","relPath":"t.png","pxWid":40,"pxHei":40,"tileGridSize":16,"spacing":4,"padding":2})";
    const std::string instance = R"({"__identifier":"Tiles","__type":"Tiles","__gridSize":16,"__cWid":2,"__cHei":2,"__tilesetDefUid":1,
        "gridTiles":[{"px":[0,0],"src":[22,2]},{"px":[16,16],"src":[2,22]}]})";
    ImportPlan plan;
    std::vector<ImportProblem> problems;
    ASSERT_TRUE(parseLdtk(projectWithLevels(levelWith(instance), tileset), "p.ldtk", FileReader(), plan, problems)) << problems[0].message;
    // 2 columns; (22-2)/20 = column 1, row 0 -> id 1; (2-2)/20 = column 0, row 1 -> id 2
    ASSERT_EQ(plan.grids[0].layers[0].cells.size(), 2u);
    EXPECT_EQ(cellValueTile(plan.grids[0].layers[0].cells[0].value), 2);   // (1, 0) (px (16, 16), y up)
    EXPECT_EQ(cellValueTile(plan.grids[0].layers[0].cells[1].value), 1);   // (0, 1) (px (0, 0))
    EXPECT_EQ(plan.tilesets[0].data.sources[0].margin, 2);
    EXPECT_EQ(plan.tilesets[0].data.sources[0].spacing, 4);
}

TEST(LdtkImporterTest, MalformedProjectsGiveParseErrorsWithPaths) {
    {
        const ImportProblem p = ldtkFailure("{\n\"defs\": 3");
        EXPECT_EQ(p.kind, "parse");
        EXPECT_GE(p.line, 1);
    }
    const std::string tileset = R"({"uid":1,"identifier":"T","relPath":"t.png","pxWid":16,"pxHei":16,"tileGridSize":16,"spacing":0,"padding":0})";
    const struct {
        std::string text;
        const char* field;
    } cases[] = {
        {R"({"levels":[]})", "defs"},
        {projectWithLevels(R"(5)"), "levels"},
        {projectWithLevels(levelWith(R"({"__identifier":"L","__type":"Tiles","__gridSize":0,"__cWid":1,"__cHei":1})")), "levels[0].layerInstances[0].__gridSize"},
        {projectWithLevels(levelWith(R"({"__identifier":"L","__type":"Tiles","__gridSize":16,"__cWid":1,"__cHei":1,"__tilesetDefUid":9,"gridTiles":[]})")), "levels[0].layerInstances[0].__tilesetDefUid"},
        {projectWithLevels(levelWith(R"({"__identifier":"L","__type":"Tiles","__gridSize":16,"__cWid":1,"__cHei":1,"__tilesetDefUid":1,"gridTiles":[{"px":[0],"src":[0,0]}]})"), tileset), "levels[0].layerInstances[0].gridTiles[0].px"},
        {projectWithLevels(levelWith(R"({"__identifier":"L","__type":"IntGrid","__gridSize":16,"__cWid":2,"__cHei":2,"layerDefUid":3,"__tilesetDefUid":1,"intGridCsv":[1]})"), tileset), "levels[0].layerInstances[0].intGridCsv"},
    };
    for (const auto& c : cases) {
        SCOPED_TRACE(c.field);
        const ImportProblem p = ldtkFailure(c.text);
        EXPECT_EQ(p.kind, "parse");
        EXPECT_EQ(p.field, c.field) << p.message;
    }
    // an IntGrid layer with auto tiles but no tileset: its generated tileset has no image
    {
        const std::string defs = R"({"defaultGridSize":16,"defs":{"layers":[{"uid":3,"identifier":"L","intGridValues":[{"value":1,"color":"#000000"}]}],"tilesets":[]},"levels":)";
        const std::string level = levelWith(R"({"__identifier":"L","__type":"IntGrid","__gridSize":16,"__cWid":1,"__cHei":1,"layerDefUid":3,"intGridCsv":[1],"autoLayerTiles":[{"px":[0,0],"src":[0,0]}]})");
        const ImportProblem p = ldtkFailure(defs + level + "}");
        EXPECT_EQ(p.kind, "parse");
        EXPECT_EQ(p.field, "levels[0].layerInstances[0].autoLayerTiles[0]") << p.message;
    }
    // an external level that cannot be read names its path field
    ImportPlan plan;
    std::vector<ImportProblem> problems;
    EXPECT_FALSE(parseLdtk(projectWithLevels(R"([{"identifier":"E","externalRelPath":"gone.ldtkl","layerInstances":null}])"), "p.ldtk", [](const std::string&, std::string&) { return false; }, plan, problems));
    ASSERT_EQ(problems.size(), 1u);
    EXPECT_EQ(problems[0].field, "levels[0].externalRelPath");
}

// ---- S106: the level-design view

TEST(LdtkImporterTest, JsonVersionOlderThanOneIsRefusedAndNewerMajorWarned) {
    const ImportProblem old = ldtkFailure(withVersion("0.9.3"));
    EXPECT_EQ(old.kind, "unsupported_version");
    EXPECT_EQ(old.field, "jsonVersion");
    EXPECT_EQ(old.fix, "open and save it in LDtk 1.x");

    const auto warnings = [](const std::string& version) {
        ImportPlan plan;
        std::vector<ImportProblem> problems;
        EXPECT_TRUE(parseLdtk(withVersion(version), "v.ldtk", FileReader(), plan, problems)) << version;
        EXPECT_EQ(plan.sourceVersion, version);
        return plan.warnings;
    };
    const std::vector<std::string> newer = warnings("2.0.0");
    ASSERT_EQ(newer.size(), 1u);
    EXPECT_NE(newer[0].find("newer major version"), std::string::npos) << newer[0];
    EXPECT_TRUE(warnings("1.5.3").empty());
    EXPECT_TRUE(warnings("1.0.0").empty());
}

TEST(LdtkImporterTest, LevelsFollowEveryWorldLayout) {
    struct Rect {
        const char* name;
        double x, y, w, h;
        int depth;
        int world;
    };
    const auto check = [](const std::string& file, ImportWorldLayout layout, const std::vector<Rect>& rects) {
        SCOPED_TRACE(file);
        const ImportPlan plan = parseLdtkFixture(file);
        ASSERT_FALSE(plan.worlds.empty());
        EXPECT_EQ(plan.worlds[0].layout, layout);
        ASSERT_EQ(plan.levels.size(), rects.size());
        for (size_t i = 0; i < rects.size(); i++) {
            const ImportLevel& level = plan.levels[i];
            EXPECT_EQ(level.name, rects[i].name);
            EXPECT_EQ(level.x, rects[i].x) << level.name;
            EXPECT_EQ(level.y, rects[i].y) << level.name;
            EXPECT_EQ(level.width, rects[i].w) << level.name;
            EXPECT_EQ(level.height, rects[i].h) << level.name;
            EXPECT_EQ(level.depth, rects[i].depth) << level.name;
            EXPECT_EQ(level.world, rects[i].world) << level.name;
        }
    };
    // Free and GridVania at (worldX, -(worldY + pxHei)), bottom-left corners, y up
    check("ldtk_levels.ldtk", ImportWorldLayout::Free, {{"Start", 0, -48, 64, 48, 0, 0}, {"Cave", 64, -48, 48, 48, 0, 0}, {"Upper", 16, 0, 32, 32, 1, 0}});
    check("ldtk_gridvania.ldtk", ImportWorldLayout::GridVania, {{"A", 0, -48, 64, 48, 0, 0}, {"B", 64, -48, 64, 48, 0, 0}, {"C", 0, -96, 128, 48, -1, 0}});
    // the linear layouts leave worldX and worldY at -1: level order, the first at the top-left
    check("ldtk_linear_h.ldtk", ImportWorldLayout::LinearHorizontal, {{"First", 0, -48, 32, 48, 0, 0}, {"Second", 32, -16, 64, 16, 0, 0}, {"Third", 96, -32, 16, 32, 0, 0}});
    check("ldtk_linear_v.ldtk", ImportWorldLayout::LinearVertical, {{"First", 0, -48, 32, 48, 0, 0}, {"Second", 0, -64, 64, 16, 0, 0}, {"Third", 0, -96, 16, 32, 0, 0}});
    check("ldtk_multiworld.ldtk", ImportWorldLayout::Free, {{"Field", 0, -32, 32, 32, 0, 0}, {"Hill", 32, -16, 32, 32, 2, 0}, {"Hall", 0, -32, 48, 32, 0, 1}, {"Crypt", 0, -96, 16, 64, 0, 1}});

    const ImportPlan gridvania = parseLdtkFixture("ldtk_gridvania.ldtk");
    EXPECT_EQ(gridvania.worlds[0].gridWidth, 64);
    EXPECT_EQ(gridvania.worlds[0].gridHeight, 48);
    const ImportPlan multi = parseLdtkFixture("ldtk_multiworld.ldtk");
    ASSERT_EQ(multi.worlds.size(), 2u);
    EXPECT_EQ(multi.worlds[0].name, "Overworld");
    EXPECT_EQ(multi.worlds[0].sourceId, "world-over");
    EXPECT_EQ(multi.worlds[0].levels, (std::vector<int>{0, 1}));
    EXPECT_EQ(multi.worlds[1].name, "Dungeon");
    EXPECT_EQ(multi.worlds[1].layout, ImportWorldLayout::LinearVertical);
    EXPECT_EQ(multi.worlds[1].levels, (std::vector<int>{2, 3}));
    // a level with no layer instances is not a level: it is reported
    const ImportPlan levels = parseLdtkFixture("ldtk_levels.ldtk");
    EXPECT_NE(noteFor(levels, "level", "Empty"), nullptr);
    EXPECT_EQ(levels.levels[0].sourceId, "lv-start");
}

TEST(LdtkImporterTest, ValuesKeepTheirNumbersAndGroups) {
    const ImportPlan plan = parseLdtkFixture("ldtk_levels.ldtk");
    const ImportLevelLayer& terrain = layerNamed(levelNamed(plan, "Start"), "Terrain");
    EXPECT_EQ(terrain.kind, ImportLayerKind::Values);
    // csv rows 1 2 0 3 / 300 7 9 0 / 1 1 1 1: LDtk's row r is y = -1 - r; 300 and the undefined 9 are reported
    std::vector<std::tuple<int, int, int>> cells;
    for (const ImportValueCell& c : terrain.values) cells.emplace_back(c.x, c.y, c.value);
    const std::vector<std::tuple<int, int, int>> expected = {{0, -3, 1}, {1, -3, 1}, {2, -3, 1}, {3, -3, 1}, {1, -2, 7}, {0, -1, 1}, {1, -1, 2}, {3, -1, 3}};
    EXPECT_EQ(cells, expected);
    const ImportNote* above = nullptr;
    const ImportNote* unknown = nullptr;
    for (const ImportNote& n : plan.notImported) {
        if (n.kind == "value_cell" && n.name == "Start/Terrain" && n.reason.find("254") != std::string::npos) above = &n;
        if (n.kind == "value_cell" && n.name == "Start/Terrain" && n.reason.find("not defined") != std::string::npos) unknown = &n;
    }
    ASSERT_NE(above, nullptr);
    EXPECT_EQ(above->count, 1);
    ASSERT_NE(unknown, nullptr);
    EXPECT_EQ(unknown->count, 1);

    ASSERT_GE(terrain.ruleAsset, 0);
    const ImportRuleAsset& asset = plan.ruleAssets[static_cast<size_t>(terrain.ruleAsset)];
    nlohmann::ordered_json doc = asset.document;
    EXPECT_EQ(asset.name, "Terrain");
    EXPECT_EQ(asset.sourceUid, 102);
    ASSERT_EQ(asset.values.size(), 4u);
    const struct {
        int value;
        const char* name;
        const char* color;
        const char* group;
    } values[] = {{1, "Solid", "#8a6a3f", "Ground"}, {2, "Dirt", "#6b4a2f", "Ground"}, {3, "Water", "#3a6fd8", "Group2"}, {7, "Value7", "#00ff00", ""}};
    for (size_t i = 0; i < 4; i++) {
        EXPECT_EQ(asset.values[i].value, values[i].value);
        EXPECT_EQ(asset.values[i].name, values[i].name);
        EXPECT_EQ(asset.values[i].color, values[i].color);
        EXPECT_EQ(asset.values[i].group, values[i].group);
    }
    EXPECT_NE(noteFor(plan, "value", "Terrain.Lava"), nullptr);
    EXPECT_EQ(doc["version"], 1);
    EXPECT_EQ(doc["next_value"], 8);
    EXPECT_EQ(doc["values"][3]["name"], "Value7");
    EXPECT_FALSE(doc["values"][3].contains("group"));
    EXPECT_TRUE(doc["layers"].empty());
    // one asset per IntGrid layer definition, shared by every level
    EXPECT_EQ(layerNamed(levelNamed(plan, "Cave"), "Terrain").ruleAsset, terrain.ruleAsset);
    EXPECT_EQ(plan.ruleAssets.size(), 1u);
}

TEST(LdtkImporterTest, StacksOffGridAndAlphaBecomeBakedTiles) {
    const ImportPlan plan = parseLdtkFixture("ldtk_levels.ldtk");
    const ImportLevel& start = levelNamed(plan, "Start");
    const ImportLevelLayer& decor = layerNamed(start, "Decor");
    EXPECT_EQ(decor.kind, ImportLayerKind::Tiles);
    EXPECT_EQ(decor.offsetX, 4.0);
    EXPECT_EQ(decor.offsetY, -8.0);
    EXPECT_FLOAT_EQ(decor.opacity, 0.75f);
    ASSERT_GE(decor.tileset, 0);
    EXPECT_EQ(plan.tilesets[static_cast<size_t>(decor.tileset)].sourceUid, 1);
    // the first tile of a cell on the grid is the cell; the rest of the stack, the translucent tile
    // and the off-grid tile are baked, with offsets from their cell's place in pixels, y up
    const std::vector<ImportCell> cells = {{3, -3, makeCellValue(5, TILE_FLIP_X | TILE_FLIP_Y), 0}, {0, -1, makeCellValue(1, 0), 0}};
    EXPECT_EQ(decor.cells, cells);
    const std::vector<ImportBakedTile> baked = {{0, -1, makeCellValue(2, 0), 0, 0, 255}, {1, -1, makeCellValue(3, 0), 0, 0, 128}, {2, -2, makeCellValue(4, 0), 4, -4, 255}};
    EXPECT_EQ(decor.baked, baked);
    const ImportNote* outside = noteFor(plan, "tile", "Start/Decor");
    ASSERT_NE(outside, nullptr);
    EXPECT_EQ(outside->count, 1);
    // no overlay layers in this view; S50's view keeps its own
    for (const ImportLevel& level : plan.levels) {
        for (const ImportLevelLayer& layer : level.layers) EXPECT_EQ(layer.name.find(" (2)"), std::string::npos) << layer.name;
    }
    bool overlay = false;
    for (const ImportGrid& grid : plan.grids) {
        for (const ImportLayer& layer : grid.layers) overlay = overlay || layer.name == "Decor (2)";
    }
    EXPECT_TRUE(overlay);
    // the layer order is back to front, as LDtk lists it top first
    std::vector<std::string> names;
    for (const ImportLevelLayer& layer : start.layers) names.push_back(layer.name);
    EXPECT_EQ(names, (std::vector<std::string>{"Far", "Terrain", "Decor", "Objects"}));
    EXPECT_NE(noteFor(plan, "parallax", "Start/Far"), nullptr);
    EXPECT_NE(noteFor(plan, "layer", "Upper/Weird"), nullptr);
}

TEST(LdtkImporterTest, ObjectsCarryEveryFieldType) {
    const ImportPlan plan = parseLdtkFixture("ldtk_levels.ldtk");
    const ImportLevelLayer& objects = layerNamed(levelNamed(plan, "Start"), "Objects");
    EXPECT_EQ(objects.kind, ImportLayerKind::Objects);
    ASSERT_EQ(objects.objects.size(), 2u);
    const ImportObject& player = objectWithId(objects, "ent-player");
    EXPECT_EQ(player.identifier, "Player");
    EXPECT_EQ(player.x, 24.0);
    EXPECT_EQ(player.y, -40.0);
    EXPECT_EQ(player.width, 16.0);
    EXPECT_EQ(player.height, 24.0);
    EXPECT_EQ(player.pivotX, 0.5);
    EXPECT_EQ(player.pivotY, 0.0);   // LDtk's pivot y 1 is the bottom
    EXPECT_FALSE(player.resizableX);
    EXPECT_EQ(player.color, "#b8de4f");
    EXPECT_EQ(player.tags, (std::vector<std::string>{"actor"}));
    EXPECT_TRUE(player.hasTile);
    EXPECT_EQ(player.tile.sourceTileset, 2);
    EXPECT_EQ(player.tile.tileset, -1);   // no tile layer uses Props
    EXPECT_EQ(player.fields.size(), 19u);  // "icon" is a Tile field: reported

    const auto one = [&](const char* name, ImportFieldType type) -> const ImportFieldValue& {
        const ImportField& f = fieldNamed(player.fields, name);
        EXPECT_EQ(f.type, type) << name;
        EXPECT_FALSE(f.isArray) << name;
        if (f.values.size() != 1) return missing<ImportFieldValue>(std::string("one value of ") + name);
        return f.values[0];
    };
    EXPECT_EQ(one("life", ImportFieldType::Int).i, 7);
    EXPECT_EQ(one("speed", ImportFieldType::Float).f, 1.5);
    EXPECT_FALSE(one("alive", ImportFieldType::Bool).b);
    EXPECT_EQ(one("title", ImportFieldType::String).s, "Bob");
    EXPECT_EQ(one("notes", ImportFieldType::Multilines).s, "line one\nline two");
    EXPECT_EQ(one("tint", ImportFieldType::Color).s, "#ff8800");
    EXPECT_EQ(one("kind", ImportFieldType::Enum).s, "Shield");
    EXPECT_EQ(fieldNamed(player.fields, "kind").enumName, "ItemType");
    EXPECT_EQ(one("script", ImportFieldType::FilePath).s, "scripts/bob.lua");
    // a point is local to the object's pivot (R46): cell (3, 0)'s centre (56, 8) from (24, 40), y up
    const ImportFieldValue& target = one("target", ImportFieldType::Point);
    EXPECT_EQ(target.x, 32.0);
    EXPECT_EQ(target.y, 32.0);
    EXPECT_EQ(one("friend", ImportFieldType::EntityRef).s, "ent-door-b");
    EXPECT_TRUE(one("mood", ImportFieldType::Enum).null);
    EXPECT_EQ(fieldNamed(player.fields, "mood").enumName, "Mood");
    EXPECT_EQ(one("reach", ImportFieldType::Float).f, 24.0);

    const auto many = [&](const char* name, ImportFieldType type) -> const std::vector<ImportFieldValue>& {
        const ImportField& f = fieldNamed(player.fields, name);
        EXPECT_EQ(f.type, type) << name;
        EXPECT_TRUE(f.isArray) << name;
        return f.values;
    };
    const std::vector<ImportFieldValue>& path = many("path", ImportFieldType::Point);
    ASSERT_EQ(path.size(), 2u);
    EXPECT_EQ(path[0].x, -16.0);
    EXPECT_EQ(path[0].y, 32.0);
    EXPECT_EQ(path[1].x, 16.0);
    EXPECT_EQ(path[1].y, 16.0);
    EXPECT_TRUE(many("loop", ImportFieldType::Point).empty());
    const std::vector<ImportFieldValue>& loot = many("loot", ImportFieldType::Enum);
    ASSERT_EQ(loot.size(), 3u);
    EXPECT_EQ(loot[0].s, "Sword");
    EXPECT_EQ(loot[1].s, "Shield");
    EXPECT_TRUE(loot[2].null);
    const std::vector<ImportFieldValue>& scores = many("scores", ImportFieldType::Int);
    ASSERT_EQ(scores.size(), 3u);
    EXPECT_EQ(scores[2].i, 3);
    const std::vector<ImportFieldValue>& links = many("links", ImportFieldType::EntityRef);
    ASSERT_EQ(links.size(), 2u);
    EXPECT_EQ(links[0].s, "ent-door-a");
    EXPECT_TRUE(links[1].null);
    const std::vector<ImportFieldValue>& palette = many("palette", ImportFieldType::Color);
    ASSERT_EQ(palette.size(), 2u);
    EXPECT_EQ(palette[1].s, "#ffffff");
    const std::vector<ImportFieldValue>& lines = many("lines", ImportFieldType::Multilines);
    ASSERT_EQ(lines.size(), 2u);
    EXPECT_EQ(lines[1].s, "b\nc");
    EXPECT_NE(noteFor(plan, "field", "Start/Player.icon"), nullptr);

    const ImportObject& door = objectWithId(objects, "ent-door-a");
    EXPECT_EQ(door.x, 0.0);
    EXPECT_EQ(door.y, -16.0);
    EXPECT_EQ(door.pivotY, 1.0);
    EXPECT_TRUE(door.resizableX);
    EXPECT_TRUE(door.resizableY);
    // a value that does not have its type's shape is reported, not guessed
    EXPECT_NE(noteFor(plan, "field", "Cave/Door.count"), nullptr);
    EXPECT_EQ(objectWithId(layerNamed(levelNamed(plan, "Cave"), "Objects"), "ent-door-b").fields.size(), 2u);
}

TEST(LdtkImporterTest, ReferencesResolveAcrossLevelsAndOutsideTargetsAreReported) {
    const ImportPlan plan = parseLdtkFixture("ldtk_levels.ldtk");
    // Start's Player names Cave's Door, Start's Door names the Player, the level field names Cave's Door
    std::vector<std::string> references;
    for (const ImportNote& n : plan.notImported) {
        if (n.kind == "reference") references.push_back(n.name);
    }
    EXPECT_EQ(references, (std::vector<std::string>{"Cave/Door.next"}));
    EXPECT_EQ(fieldNamed(levelNamed(plan, "Start").fields, "boss").values[0].s, "ent-door-b");
}

TEST(LdtkImporterTest, EntityDefinitionsGiveFieldsGizmosAndLimits) {
    const ImportPlan plan = parseLdtkFixture("ldtk_levels.ldtk");
    ASSERT_EQ(plan.entityDefs.size(), 2u);
    const ImportEntityDef& player = plan.entityDefs[0];
    EXPECT_EQ(player.identifier, "Player");
    EXPECT_EQ(player.uid, 200);
    EXPECT_EQ(player.color, "#b8de4f");
    EXPECT_EQ(player.width, 16);
    EXPECT_EQ(player.height, 24);
    EXPECT_EQ(player.pivotX, 0.5);
    EXPECT_EQ(player.pivotY, 0.0);
    EXPECT_EQ(player.maxCount, 1);
    EXPECT_EQ(player.limitScope, "level");
    EXPECT_EQ(player.limitBehavior, "move_last");
    EXPECT_EQ(player.tags, (std::vector<std::string>{"actor"}));
    EXPECT_TRUE(player.hasTile);
    EXPECT_EQ(player.fields.size(), 19u);
    EXPECT_NE(noteFor(plan, "field_def", "Player.icon"), nullptr);

    const ImportFieldDef& life = fieldDefNamed(player.fields, "life");
    EXPECT_EQ(life.type, ImportFieldType::Int);
    EXPECT_TRUE(life.hasMin);
    EXPECT_EQ(life.min, 1.0);
    EXPECT_TRUE(life.hasMax);
    EXPECT_EQ(life.max, 10.0);
    EXPECT_TRUE(life.hasDefault);
    EXPECT_EQ(life.defaultValue.i, 3);
    EXPECT_EQ(life.gizmo, "label");
    EXPECT_EQ(life.tooltip, "Hit points");
    const ImportFieldDef& speed = fieldDefNamed(player.fields, "speed");
    EXPECT_EQ(speed.gizmo, "radius");
    EXPECT_EQ(speed.gizmoUnit, "cells");
    EXPECT_EQ(speed.defaultValue.f, 2.5);
    EXPECT_EQ(fieldDefNamed(player.fields, "reach").gizmo, "radius");
    EXPECT_EQ(fieldDefNamed(player.fields, "reach").gizmoUnit, "");
    EXPECT_TRUE(fieldDefNamed(player.fields, "alive").defaultValue.b);
    EXPECT_EQ(fieldDefNamed(player.fields, "notes").type, ImportFieldType::Multilines);
    const ImportFieldDef& tint = fieldDefNamed(player.fields, "tint");
    EXPECT_EQ(tint.gizmo, "tint");
    EXPECT_EQ(tint.defaultValue.s, "#11aa33");
    const ImportFieldDef& kind = fieldDefNamed(player.fields, "kind");
    EXPECT_EQ(kind.type, ImportFieldType::Enum);
    EXPECT_EQ(kind.enumName, "ItemType");
    EXPECT_EQ(kind.defaultValue.s, "Sword");
    EXPECT_EQ(kind.color, "#e43b44");
    EXPECT_EQ(fieldDefNamed(player.fields, "target").gizmo, "points");
    const ImportFieldDef& friendRef = fieldDefNamed(player.fields, "friend");
    EXPECT_EQ(friendRef.type, ImportFieldType::EntityRef);
    EXPECT_FALSE(friendRef.canBeNull);
    EXPECT_EQ(friendRef.gizmo, "link");
    EXPECT_TRUE(friendRef.autoChain);
    EXPECT_EQ(fieldDefNamed(player.fields, "path").gizmo, "path");
    EXPECT_TRUE(fieldDefNamed(player.fields, "path").isArray);
    EXPECT_EQ(fieldDefNamed(player.fields, "loop").gizmo, "loop");
    EXPECT_EQ(fieldDefNamed(player.fields, "loot").gizmo, "label");
    EXPECT_EQ(fieldDefNamed(player.fields, "links").gizmo, "link");
    EXPECT_EQ(fieldDefNamed(player.fields, "mood").enumName, "Mood");

    const ImportEntityDef& door = plan.entityDefs[1];
    EXPECT_TRUE(door.resizableX);
    EXPECT_TRUE(door.resizableY);
    EXPECT_EQ(door.maxCount, 2);
    EXPECT_EQ(door.limitScope, "world");
    EXPECT_EQ(door.limitBehavior, "prevent");
    EXPECT_EQ(door.pivotY, 1.0);
    EXPECT_EQ(fieldDefNamed(door.fields, "locked").gizmo, "");

    std::vector<std::string> levelFields;
    for (const ImportFieldDef& f : plan.levelFieldDefs) levelFields.push_back(f.name);
    EXPECT_EQ(levelFields, (std::vector<std::string>{"music", "difficulty", "spawn", "boss"}));
    EXPECT_NE(noteFor(plan, "field_def", "level.art"), nullptr);
}

TEST(LdtkImporterTest, EnumsLevelFieldsAndBackgrounds) {
    const ImportPlan plan = parseLdtkFixture("ldtk_levels.ldtk");
    ASSERT_EQ(plan.enums.size(), 2u);
    EXPECT_EQ(plan.enums[0].name, "ItemType");
    EXPECT_EQ(plan.enums[0].externalFile, "");
    ASSERT_EQ(plan.enums[0].values.size(), 2u);
    EXPECT_EQ(plan.enums[0].values[0].name, "Sword");
    EXPECT_EQ(plan.enums[0].values[0].color, "#ff0000");
    EXPECT_EQ(plan.enums[0].values[1].color, "#00ff00");
    EXPECT_EQ(plan.enums[1].name, "Mood");
    EXPECT_EQ(plan.enums[1].externalFile, "enums/mood.hx");
    EXPECT_EQ(plan.enums[1].values[0].color, "#0000ff");
    EXPECT_EQ(plan.enums[1].values[1].color, "#000000");

    const ImportLevel& start = levelNamed(plan, "Start");
    EXPECT_EQ(start.fields.size(), 4u);   // "art" is a Tile field: reported
    EXPECT_EQ(fieldNamed(start.fields, "music").values[0].s, "audio/start.ogg");
    EXPECT_EQ(fieldNamed(start.fields, "difficulty").values[0].i, 2);
    // a level's points are local to its bottom-left corner: cell (1, 2)'s centre of a 48 px tall level
    const ImportFieldValue& spawn = fieldNamed(start.fields, "spawn").values[0];
    EXPECT_EQ(spawn.x, 24.0);
    EXPECT_EQ(spawn.y, 8.0);
    EXPECT_NE(noteFor(plan, "field", "Start.art"), nullptr);
    const ImportLevel& cave = levelNamed(plan, "Cave");
    EXPECT_TRUE(fieldNamed(cave.fields, "music").values[0].null);

    const ImportLevelBackground& bg = start.background;
    EXPECT_EQ(bg.color, "#112233");
    EXPECT_EQ(bg.image, "art/sky.png");
    EXPECT_EQ(bg.mode, "cover");
    EXPECT_EQ(bg.pivotX, 0.5);
    EXPECT_EQ(bg.pivotY, 0.75);
    EXPECT_EQ(bg.x, -8.0);
    EXPECT_EQ(bg.y, 4.0);
    EXPECT_EQ(bg.scaleX, 2.0);
    EXPECT_EQ(bg.cropY, 2.0);
    EXPECT_EQ(bg.cropWidth, 40.0);
    EXPECT_EQ(bg.cropHeight, 26.0);
    EXPECT_EQ(cave.background.color, "#40465b");
    EXPECT_EQ(cave.background.image, "");
    EXPECT_NE(noteFor(plan, "tileset", "Props"), nullptr);
}

TEST(LdtkImporterTest, RulesBecomeATileRulesDocument) {
    const ImportPlan plan = parseLdtkFixture("ldtk_rules_exact.ldtk");
    ASSERT_EQ(plan.ruleAssets.size(), 1u);
    const ImportRuleAsset& asset = plan.ruleAssets[0];
    nlohmann::ordered_json doc = asset.document;
    EXPECT_EQ(doc["name"], "Ground");
    EXPECT_EQ(doc["next_value"], 5);
    EXPECT_EQ(doc["next_id"], 143);
    // §6.2's key order
    std::vector<std::string> keys;
    for (auto it = doc.begin(); it != doc.end(); ++it) keys.push_back(it.key());
    EXPECT_EQ(keys, (std::vector<std::string>{"version", "name", "next_value", "next_id", "values", "layers"}));
    ASSERT_EQ(doc["layers"].size(), 2u);
    EXPECT_EQ(doc["layers"][0]["name"], "Ground");
    EXPECT_TRUE(doc["layers"][0]["tileset"].is_null());
    EXPECT_EQ(doc["layers"][1]["name"], "Shadows");
    ASSERT_EQ(asset.layerTilesets.size(), 2u);
    ASSERT_GE(asset.layerTilesets[0], 0);
    EXPECT_EQ(plan.tilesets[static_cast<size_t>(asset.layerTilesets[0])].opaqueTiles, (std::vector<int32_t>{10, 30}));
    nlohmann::ordered_json groups = doc["layers"][0]["groups"];
    ASSERT_EQ(groups.size(), 3u);
    EXPECT_EQ(groups[0]["name"], "Walls");
    EXPECT_EQ(groups[0]["color"], "#ff8800");
    EXPECT_EQ(groups[0]["rules"].size(), 17u);
    EXPECT_EQ(groups[1]["optional"], true);
    EXPECT_EQ(groups[2]["enabled"], false);
    EXPECT_TRUE(plan.notImported.empty()) << plan.notImported[0].kind << " " << plan.notImported[0].name << ": " << plan.notImported[0].reason;
    EXPECT_TRUE(asset.notes.empty());
    EXPECT_TRUE(asset.inexactLayers.empty());

    using J = nlohmann::ordered_json;
    const auto pattern = [&](int64_t id) { return ruleWithId(doc, id)["pattern"]; };
    // top row first in both formats, so the rows keep their order
    EXPECT_EQ(pattern(102), (J{". _ .", "_ Solid .", ". . ."}));
    EXPECT_EQ(ruleWithId(doc, 102)["mirror"], "x");
    EXPECT_EQ(ruleWithId(doc, 102)["tiles"], (J{2}));
    EXPECT_FALSE(ruleWithId(doc, 102).contains("stop"));   // breakOnMatch is R16's default stop
    EXPECT_EQ(ruleWithId(doc, 102)["outside"], "fail");
    EXPECT_EQ(pattern(103), (J{". . .", ". #Earth !Water", ". . ."}));
    EXPECT_EQ(ruleWithId(doc, 103)["stop"], false);
    // LDtk's tileYOffset -3 is 3 pixels down there, up here
    EXPECT_EQ(ruleWithId(doc, 103)["offset"], (J{2, 3}));
    EXPECT_EQ(ruleWithId(doc, 103)["alpha"], 0.5);
    EXPECT_EQ(pattern(104), (J{"*"}));
    // (row - 1) % 3 == 0 on rows counted down is (y - 1) floor-mod 3 == 0 on y = -1 - row
    EXPECT_EQ(ruleWithId(doc, 104)["every"], (J{{"x", 2}, {"y", 3}, {"offset_x", 1}, {"offset_y", 1}}));
    EXPECT_EQ(ruleWithId(doc, 105)["every"], (J{{"x", 2}, {"y", 2}, {"offset_y", 1}}));
    EXPECT_EQ(ruleWithId(doc, 105)["checker"], "columns");
    EXPECT_EQ(ruleWithId(doc, 106)["every"], (J{{"x", 2}, {"y", 3}, {"offset_x", 1}, {"offset_y", 1}}));
    EXPECT_EQ(ruleWithId(doc, 106)["checker"], "rows");
    EXPECT_EQ(ruleWithId(doc, 107)["outside"], "fail");
    EXPECT_EQ(ruleWithId(doc, 108)["outside"], "empty");
    EXPECT_EQ(ruleWithId(doc, 109)["outside"], "Solid");
    // a stamp's pivot (0.5, 1) of 2 x 2 tiles: the bottom-left tile on the cell, half a cell left
    EXPECT_EQ(ruleWithId(doc, 110)["stamps"], (J{{{"tiles", J{J{16, 17}, J{24, 25}}}, {"anchor", J{0, 0}}}}));
    EXPECT_EQ(ruleWithId(doc, 110)["offset"], (J{-8, 0}));
    EXPECT_EQ(ruleWithId(doc, 111)["stamps"], (J{{{"tiles", J::array({J{40, 41, 42}})}, {"anchor", J{0, 0}}}}));
    EXPECT_EQ(ruleWithId(doc, 111)["mirror"], "x");
    EXPECT_EQ(ruleWithId(doc, 111)["offset"], (J{1, 0}));
    EXPECT_EQ(ruleWithId(doc, 112)["enabled"], false);
    EXPECT_EQ(pattern(115), (J{". . . . .", ". . Solid . .", ". . Solid . .", ". . . . .", ". . _ . ."}));
    EXPECT_EQ(pattern(116), (J{". . .", ". Solid .", ". !#Liquid ."}));
    EXPECT_EQ(ruleWithId(doc, 116)["mirror"], "y");   // LDtk's own tidy step dropped the mirror that changes nothing
    EXPECT_EQ(pattern(117), (J{". !Solid .", ". * .", ". . ."}));
    EXPECT_EQ(pattern(141), (J{". Solid .", ". _ .", ". . ."}));
    EXPECT_EQ(pattern(142), (J{"Water"}));
    // salts are stable and differ per rule
    const ImportPlan again = parseLdtkFixture("ldtk_rules_exact.ldtk");
    std::set<uint32_t> salts;
    for (int64_t id : {101, 102, 103, 141, 142}) {
        EXPECT_EQ(ruleWithId(doc, id)["salt"], ruleWithId(again.ruleAssets.at(0).document, id)["salt"]);
        salts.insert(ruleWithId(doc, id)["salt"].get<uint32_t>());
    }
    EXPECT_EQ(salts.size(), 5u);

    // each level: the Values layer, its rule layer's art and the auto-layer reading it
    const ImportLevel& a = levelNamed(plan, "A");
    ASSERT_EQ(a.layers.size(), 3u);
    EXPECT_EQ(a.layers[0].kind, ImportLayerKind::Values);
    EXPECT_EQ(a.layers[0].name, "Ground");
    const ImportLevelLayer& art = a.layers[1];
    EXPECT_EQ(art.kind, ImportLayerKind::Rules);
    EXPECT_EQ(art.name, "Ground Tiles");
    EXPECT_EQ(art.sourceId, "rx-A-ground:rules");
    EXPECT_EQ(art.ruleAsset, 0);
    EXPECT_EQ(art.ruleLayer, "Ground");
    EXPECT_EQ(art.valueSource, 0);
    EXPECT_EQ(art.enabledGroups, (std::vector<std::string>{"Deco"}));
    EXPECT_EQ(art.seed, 7u);
    EXPECT_EQ(art.baked.size(), 137u);
    const ImportLevelLayer& shadows = a.layers[2];
    EXPECT_EQ(shadows.kind, ImportLayerKind::Rules);
    EXPECT_EQ(shadows.ruleLayer, "Shadows");
    EXPECT_EQ(shadows.valueSource, 0);
    EXPECT_EQ(shadows.baked.size(), 11u);
    EXPECT_TRUE(levelNamed(plan, "B").layers[1].enabledGroups.empty());
    // baked tiles sit at the cell their rule matched, offsets y up: rule 103's (2, 3) at alpha 0.5,
    // and rule 110's stamp tile 16 a row above its anchor, half a cell left
    bool sawOffset = false;
    bool sawStamp = false;
    for (const ImportBakedTile& t : art.baked) {
        if (cellValueTile(t.value) == 3) {
            sawOffset = true;
            EXPECT_EQ(t.offsetX, 2);
            EXPECT_EQ(t.offsetY, 3);
            EXPECT_EQ(t.alpha, 128);
        }
        // (rule 116 draws tile 16 too, unshifted)
        if (cellValueTile(t.value) == 16 && t.offsetX == -8 && t.offsetY == 16 && cellValueFlags(t.value) == 0) sawStamp = true;
    }
    EXPECT_TRUE(sawOffset);
    EXPECT_TRUE(sawStamp);
}

TEST(LdtkImporterTest, RuleFeaturesConvertOrAreReported) {
    const ImportPlan plan = parseLdtkFixture("ldtk_rules_features.ldtk");
    ASSERT_EQ(plan.ruleAssets.size(), 1u);
    const ImportRuleAsset& asset = plan.ruleAssets[0];
    nlohmann::ordered_json doc = asset.document;
    using J = nlohmann::ordered_json;
    EXPECT_EQ(ruleWithId(doc, 201)["chance"], 0.4);
    EXPECT_EQ(ruleWithId(doc, 202)["noise"], (J{{"scale", 4}, {"octaves", 3}, {"seed", 777}, {"coverage", 0.5}}));
    EXPECT_EQ(ruleWithId(doc, 203)["tiles"], (J{3, 4, 5}));
    // LDtk's random y offset of -1 to 4 down is -4 to 1 up
    EXPECT_EQ(ruleWithId(doc, 204)["jitter"], (J{{"x", J{-2, 3}}, {"y", J{-4, 1}}}));
    EXPECT_EQ(ruleWithId(doc, 211)["stamps"], (J{{{"tiles", J::array({J{0, nullptr, 2}})}, {"anchor", J{0, 0}}}}));
    EXPECT_EQ(ruleWithId(doc, 212)["stamps"].size(), 2u);
    EXPECT_EQ(ruleWithId(doc, 212)["offset"], (J{-8, 0}));
    EXPECT_EQ(ruleWithId(doc, 214)["outside"], "fail");   // 300 is not in the table
    EXPECT_EQ(ruleWithId(doc, 216)["stamps"], (J{{{"tiles", J{J{20, 21}, J{28, 29}}}, {"anchor", J{0, 1}}}}));
    nlohmann::ordered_json groups = doc["layers"][0]["groups"];
    ASSERT_EQ(groups.size(), 3u);
    EXPECT_EQ(groups[0]["rules"].size(), 10u);
    EXPECT_EQ(groups[2]["name"], "Random 2");

    // 215 and 217: checkers the solver reads differently from LDtk are not converted
    for (int64_t id : {205, 206, 207, 208, 209, 210, 213, 215, 217}) {
        EXPECT_NE(noteFor(plan, "rule", "Ground/Ground/Random#" + std::to_string(id)), nullptr) << id;
    }
    // converted, but where Tile Rules and LDtk differ by design: uneven stamp pivots, a mirror
    // equal to another mirror without break-on-match, an opaque stamp tile without break-on-match
    for (int64_t id : {212, 218, 219}) {
        EXPECT_NE(noteFor(plan, "rule_inexact", "Ground/Ground/Random#" + std::to_string(id)), nullptr) << id;
    }
    EXPECT_EQ(asset.inexactLayers, (std::vector<std::string>{"Ground"}));
    EXPECT_NE(noteFor(plan, "biome", "Ground/Ground/Snowy"), nullptr);
    EXPECT_NE(noteFor(plan, "value", "Ground.Deep"), nullptr);
    const ImportNote* orphanGroups = noteFor(plan, "rule_group", "Orphan");
    ASSERT_NE(orphanGroups, nullptr);
    EXPECT_NE(orphanGroups->reason.find("no IntGrid layer"), std::string::npos);
    const ImportNote* unusedRules = noteFor(plan, "rule", "Unused");
    ASSERT_NE(unusedRules, nullptr);
    EXPECT_EQ(unusedRules->count, 2);
    const ImportNote* unusedValues = noteFor(plan, "value", "Unused");
    ASSERT_NE(unusedValues, nullptr);
    EXPECT_EQ(unusedValues->count, 2);
    const ImportLevelLayer& orphan = layerNamed(levelNamed(plan, "Features"), "Orphan");
    EXPECT_EQ(orphan.kind, ImportLayerKind::Rules);
    EXPECT_EQ(orphan.ruleAsset, -1);

    // what a rules import changes against the baked tiles is said (R71)
    std::string notes;
    for (const std::string& n : asset.notes) notes += n + "\n";
    EXPECT_NE(notes.find("4 rules choose at random"), std::string::npos) << notes;
    EXPECT_NE(notes.find("1 rules use LDtk's Perlin filter"), std::string::npos) << notes;
}

// Every generated document is one the Tile Rules asset reads and validates without a problem
TEST(LdtkImporterTest, DocumentsPassTheTileRulesParser) {
    int documents = 0;
    for (const std::string& file : ldtkFixtures()) {
        SCOPED_TRACE(file);
        const ImportPlan plan = parseLdtkFixture(file);
        for (const ImportRuleAsset& asset : plan.ruleAssets) {
            SCOPED_TRACE(asset.name);
            TileRulesData data;
            std::vector<TilesetProblem> problems;
            EXPECT_TRUE(tilerules::parse(asset.document.dump(), data, problems));
            for (const TilesetProblem& p : problems) ADD_FAILURE() << "parse: " << p.kind << " " << p.field << ": " << p.message;
            std::vector<const TilesetData*> tilesets;
            for (int index : asset.layerTilesets) tilesets.push_back(index >= 0 ? &plan.tilesets[static_cast<size_t>(index)].data : nullptr);
            problems.clear();
            tilerules::validate(data, problems, &tilesets);
            for (const TilesetProblem& p : problems) ADD_FAILURE() << "validate: " << p.kind << " " << p.field << ": " << p.message;
            EXPECT_EQ(data.layers.size(), asset.layerTilesets.size());
            for (const TileRuleLayer& layer : data.layers) {
                for (const TileRuleGroup& group : layer.groups) {
                    for (const TileRule& rule : group.rules) EXPECT_NE(rule.salt, 0u) << rule.id;
                }
            }
            documents++;
        }
    }
    EXPECT_GE(documents, 4);
}

// AC20 (R71): with auto_layers "rules", the imported values, rule layer, seed and enabled groups
// solve to exactly the file's baked tiles
TEST(LdtkImporterTest, RulesSolveToTheBakedTiles) {
    const ImportPlan plan = parseLdtkFixture("ldtk_rules_exact.ldtk");
    ASSERT_EQ(plan.ruleAssets.size(), 1u);
    EXPECT_TRUE(plan.ruleAssets[0].inexactLayers.empty());
    int layers = 0;
    size_t baked = 0;
    std::vector<std::string> mismatches;
    for (const ImportLevel& level : plan.levels) {
        for (const ImportLevelLayer& layer : level.layers) {
            if (!solvesToBakedTiles(plan, level, layer, mismatches)) continue;
            layers++;
            baked += layer.baked.size();
        }
    }
    EXPECT_EQ(layers, 4);
    EXPECT_EQ(baked, 137u + 11u + 167u + 4u);
    for (const std::string& m : mismatches) ADD_FAILURE() << m;
}

// AC20 on real projects: the same comparison over every .ldtk of the directory named by
// JASPER_LDTK_SAMPLES (LDtk's samples are not in the repository), for the rule layers the
// importer calls exact. Run by hand: --gtest_also_run_disabled_tests
TEST(LdtkImporterTest, DISABLED_LdtkRealFilesRulesMatchBake) {
    const char* dir = std::getenv("JASPER_LDTK_SAMPLES");
    ASSERT_NE(dir, nullptr) << "set JASPER_LDTK_SAMPLES to a directory of .ldtk files";
    const std::filesystem::path root(dir);
    std::vector<std::filesystem::path> files;
    for (const auto& entry : std::filesystem::directory_iterator(root)) {
        if (entry.path().extension() == ".ldtk") files.push_back(entry.path());
    }
    std::sort(files.begin(), files.end());
    ASSERT_FALSE(files.empty()) << root;
    const FileReader reader = [&](const std::string& path, std::string& out) {
        std::ifstream in(root / path, std::ios::binary);
        if (!in) return false;
        out.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
        return true;
    };
    int compared = 0;
    for (const std::filesystem::path& file : files) {
        SCOPED_TRACE(file.filename().string());
        std::ifstream in(file, std::ios::binary);
        const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        ImportPlan plan;
        std::vector<ImportProblem> problems;
        ASSERT_TRUE(parseLdtk(text, file.filename().string(), reader, plan, problems)) << (problems.empty() ? std::string() : problems[0].message);
        std::vector<std::string> mismatches;
        for (const ImportLevel& level : plan.levels) {
            for (const ImportLevelLayer& layer : level.layers) {
                if (layer.ruleAsset < 0) continue;
                const std::vector<std::string>& inexact = plan.ruleAssets[static_cast<size_t>(layer.ruleAsset)].inexactLayers;
                if (std::find(inexact.begin(), inexact.end(), layer.ruleLayer) != inexact.end()) continue;
                if (solvesToBakedTiles(plan, level, layer, mismatches)) compared++;
            }
        }
        for (const std::string& m : mismatches) ADD_FAILURE() << m;
    }
    EXPECT_GT(compared, 0);
}

// AC21: every source item is imported or reported. The test counts the source items itself, so an
// item the importer drops without a note fails it
TEST(LdtkImporterTest, ReportAccountsForEveryItem) {
    using nlohmann::json;
    for (const std::string& file : ldtkFixtures()) {
        SCOPED_TRACE(file);
        const ImportPlan plan = parseLdtkFixture(file);
        const json root = json::parse(readFixture(file));
        std::map<std::string, int64_t> source;
        const auto size = [](const json& o, const char* key) -> int64_t {
            const auto it = o.find(key);
            return it != o.end() && it->is_array() ? static_cast<int64_t>(it->size()) : 0;
        };

        const json& defs = root["defs"];
        source["tileset"] = size(defs, "tilesets");
        source["entity_def"] = size(defs, "entities");
        source["enum"] = size(defs, "enums") + size(defs, "externalEnums");
        source["field_def"] = size(defs, "levelFields");
        for (const json& e : defs.value("entities", json::array())) source["field_def"] += size(e, "fieldDefs");
        for (const json& l : defs.value("layers", json::array())) {
            source["value"] += size(l, "intGridValues");
            source["rule_group"] += size(l, "autoRuleGroups");
            for (const json& g : l.value("autoRuleGroups", json::array())) source["rule"] += size(g, "rules");
        }

        std::vector<const json*> worlds;
        if (size(root, "worlds") > 0) {
            for (const json& w : root["worlds"]) worlds.push_back(&w);
        } else {
            worlds.push_back(&root);
        }
        source["world"] = static_cast<int64_t>(worlds.size());
        std::vector<json> externals;
        for (const json* world : worlds) {
            for (const json& inlineLevel : world->value("levels", json::array())) {
                source["level"]++;
                const json* level = &inlineLevel;
                if (!level->contains("layerInstances") || !(*level)["layerInstances"].is_array()) {
                    if (level->value("externalRelPath", json()).is_string()) {
                        externals.push_back(json::parse(readFixture((*level)["externalRelPath"].get<std::string>())));
                        level = &externals.back();
                    }
                }
                source["field"] += size(*level, "fieldInstances");
                if (!level->contains("layerInstances") || !(*level)["layerInstances"].is_array()) continue;
                for (const json& layer : (*level)["layerInstances"]) {
                    source["layer"]++;
                    source["tile"] += size(layer, "gridTiles") + size(layer, "autoLayerTiles");
                    for (const json& v : layer.value("intGridCsv", json::array())) source["value_cell"] += v.get<int64_t>() != 0 ? 1 : 0;
                    for (const json& e : layer.value("entityInstances", json::array())) {
                        source["entity"]++;
                        source["field"] += size(e, "fieldInstances");
                    }
                }
            }
        }

        std::map<std::string, int64_t> imported;
        imported["world"] = static_cast<int64_t>(plan.worlds.size());
        imported["level"] = static_cast<int64_t>(plan.levels.size());
        imported["entity_def"] = static_cast<int64_t>(plan.entityDefs.size());
        imported["enum"] = static_cast<int64_t>(plan.enums.size());
        imported["field_def"] = static_cast<int64_t>(plan.levelFieldDefs.size());
        for (const ImportEntityDef& d : plan.entityDefs) imported["field_def"] += static_cast<int64_t>(d.fields.size());
        for (const ImportTileset& t : plan.tilesets) imported["tileset"] += t.sourceUid >= 0 ? 1 : 0;
        for (const ImportRuleAsset& asset : plan.ruleAssets) {
            imported["value"] += static_cast<int64_t>(asset.values.size());
            for (const auto& layer : asset.document.at("layers")) {
                imported["rule_group"] += static_cast<int64_t>(layer.at("groups").size());
                for (const auto& group : layer.at("groups")) imported["rule"] += static_cast<int64_t>(group.at("rules").size());
            }
        }
        for (const ImportLevel& level : plan.levels) {
            imported["field"] += static_cast<int64_t>(level.fields.size());
            for (const ImportLevelLayer& layer : level.layers) {
                // an IntGrid layer is two layers here: its values and its art
                const std::string suffix = ":rules";
                const bool art = layer.sourceId.size() >= suffix.size() && layer.sourceId.compare(layer.sourceId.size() - suffix.size(), suffix.size(), suffix) == 0;
                imported["layer"] += art ? 0 : 1;
                imported["tile"] += static_cast<int64_t>(layer.cells.size() + layer.baked.size());
                imported["value_cell"] += static_cast<int64_t>(layer.values.size());
                imported["entity"] += static_cast<int64_t>(layer.objects.size());
                for (const ImportObject& o : layer.objects) imported["field"] += static_cast<int64_t>(o.fields.size());
            }
        }

        std::map<std::string, int64_t> reported;
        for (const ImportNote& n : plan.notImported) reported[n.kind] += n.count;
        for (const auto& [kind, count] : source) {
            EXPECT_EQ(count, imported[kind] + reported[kind]) << kind << ": " << imported[kind] << " imported, " << reported[kind] << " reported";
        }
        EXPECT_GT(source["level"], 0);
    }
}

TEST(LdtkImporterTest, CorruptProjectsNeverCrash) {
    std::mt19937 random(777);
    int runs = 0;
    for (const char* file : {"project.ldtk", "external.ldtk", "external/Ext_0.ldtkl", "ldtk_levels.ldtk", "ldtk_multiworld.ldtk", "ldtk_rules_exact.ldtk", "ldtk_rules_features.ldtk"}) {
        const std::string text = readFixture(file);
        ASSERT_FALSE(text.empty()) << file;
        auto checkParse = [&](std::string_view input) {
            ImportPlan plan;
            std::vector<ImportProblem> problems;
            const bool ok = parseLdtk(input, file, fixtureReader(), plan, problems);
            if (input.empty()) {
                EXPECT_FALSE(ok) << file;
            }
            if (!ok) {
                ASSERT_FALSE(problems.empty()) << file;
                EXPECT_FALSE(problems.front().message.empty()) << file;
            }
            runs++;
        };
        for (size_t cut = 0; cut < text.size(); cut += std::max<size_t>(1, text.size() / 48)) {
            checkParse(std::string_view(text).substr(0, cut));
        }
        for (int round = 0; round < 64; round++) {
            std::string corrupt = text;
            for (int i = 0; i < 16; i++) {
                std::uniform_int_distribution<size_t> position(0, corrupt.size() - 1);
                std::uniform_int_distribution<int> value(0, 255);
                corrupt[position(random)] = static_cast<char>(value(random));
            }
            checkParse(corrupt);
        }
    }
    EXPECT_GT(runs, 700);
}

}  // namespace LdtkImporterTest_cpp
