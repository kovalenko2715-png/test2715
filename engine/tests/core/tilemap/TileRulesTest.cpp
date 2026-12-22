// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

// AC2 (docs/specs/S106-level-design.md R1, R10-R15, R20, R21, R32, R139, §6.2): the .tilerules
// document loads and saves byte-identically, every pattern token reads and writes, patterns are
// stored trimmed, omitted keys take their defaults, each R32 error comes back typed with its fix,
// and value numbers and rule ids are never reused after deletes. TileRulesPool loads a file and
// resolves its tile names against the rule layer's tileset.

#include "tilemap/TileRules.h"
#include "tilemap/TileRulesPool.h"
#include "tilemap/Tileset.h"
#include "tilemap/TilesetPool.h"

#include "TestTempDir.h"

#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

namespace TileRulesTest_cpp {

using namespace jasperengine;

namespace {

    // what write() produces for §6.2's example (tile names replaced by ids, a GUID filled in)
    const char* const kCanonical = R"({
  "version": 1,
  "name": "Cave",
  "next_value": 4,
  "next_id": 60,
  "values": [
    {"value": 1, "name": "Solid", "color": "#8a6a3f", "group": "Ground", "collision": "solid"},
    {"value": 2, "name": "Platform", "color": "#c9a66b", "collision": {"kind": "one_way", "direction": "up"}},
    {"value": 3, "name": "Water", "color": "#3a6fd8", "collision": "sensor", "nav_area": 2}
  ],
  "layers": [
    {"name": "Walls", "tileset": {"path": "tiles/cave.tileset", "guid": "0123456789abcdef0123456789abcdef"}, "outside": "extend", "groups": [
      {"name": "Ground", "color": "#8a6a3f", "template": {"name": "blob_47", "origin": [0, 0], "value": "Solid"}, "rules": [
        {"id": 12, "salt": 2839104417, "piece": "edge_n", "pattern": [". _ .", ". Solid .", ". . ."], "tiles": [52, {"tile": 53, "weight": 0.25}]},
        {"id": 13, "salt": 77120934, "piece": "full", "pattern": ["Solid"], "tiles": [1, 2, 3]}
      ]},
      {"name": "Plants", "optional": true, "rules": [
        {"id": 40, "salt": 5120377, "pattern": [". _ .", ". _ .", ". #Ground ."], "stop": false, "tiles": [7, 8], "chance": 0.3, "jitter": {"x": [-2, 2], "y": [0, 0]}, "noise": {"scale": 6, "octaves": 2, "seed": 9, "coverage": 0.4}},
        {"id": 41, "salt": 91822, "pattern": [". _ .", ". _ .", ". Solid ."], "stop": false, "stamps": [{"tiles": [[10, 11], [22, 23]], "anchor": [0, 0]}], "chance": 0.05, "every": {"x": 3, "y": 1}}
      ]}
    ]}
  ]
}
)";

    TileRulesData rulesParsed(const std::string& text, std::vector<TilesetProblem>* problemsOut = nullptr){
        TileRulesData data;
        std::vector<TilesetProblem> problems;
        EXPECT_TRUE(tilerules::parse(text, data, problems)) << (problems.empty() ? std::string() : problems.back().field + ": " + problems.back().message);
        if (problemsOut)
            *problemsOut = problems;
        return data;
    }

    // a document around one rule layer's rules (the values Solid 1 in group Ground, Water 2)
    std::string rulesDoc(const std::string& rules, const std::string& extraValues = std::string()){
        return R"({"version": 1, "next_id": 100, "values": [{"value": 1, "name": "Solid", "group": "Ground"}, {"value": 2, "name": "Water"})" + extraValues +
               R"(], "layers": [{"name": "Walls", "groups": [{"name": "G", "rules": [)" + rules + "]}]}]}";
    }

    bool rulesHasProblem(const std::vector<TilesetProblem>& problems, const std::string& kind, std::string* fix = nullptr){
        for (const TilesetProblem& problem : problems){
            if (problem.kind == kind){
                if (fix)
                    *fix = problem.fix;
                return true;
            }
        }
        return false;
    }

    std::vector<TilesetProblem> rulesValidated(const TileRulesData& data, const std::vector<const TilesetData*>* tilesets = nullptr){
        std::vector<TilesetProblem> problems;
        tilerules::validate(data, problems, tilesets);
        return problems;
    }

}

// R10, R139, §6.2: keys in the documented order, one value per line, rules one per line, and the
// bytes come back unchanged
TEST(TileRules, LoadAndSaveAreByteIdentical){
    const TileRulesData data = rulesParsed(kCanonical);
    EXPECT_EQ(tilerules::write(data), kCanonical);
    TileRulesData again;
    std::vector<TilesetProblem> problems;
    ASSERT_TRUE(tilerules::parse(tilerules::write(data), again, problems));
    EXPECT_TRUE(again == data);
    EXPECT_TRUE(problems.empty());
    EXPECT_TRUE(rulesValidated(data).empty()) << rulesValidated(data).front().message;
}

TEST(TileRules, ReadsTheSpecDocument){
    const TileRulesData data = rulesParsed(kCanonical);
    ASSERT_EQ(data.values.size(), 3u);
    EXPECT_EQ(data.values[1].collision, TileValueCollision::OneWay);
    EXPECT_EQ(data.values[1].oneWay, TileOneWayDirection::Up);
    EXPECT_EQ(data.values[2].navArea, 2);
    ASSERT_EQ(data.layers.size(), 1u);
    const TileRuleLayer& layer = data.layers[0];
    EXPECT_EQ(layer.tileset.path, "tiles/cave.tileset");
    EXPECT_EQ(layer.outside.mode, TileOutside::Mode::Extend);
    ASSERT_EQ(layer.groups.size(), 2u);
    EXPECT_EQ(layer.groups[0].templateRef.name, "blob_47");
    EXPECT_TRUE(layer.groups[1].optional);
    const TileRule& plants = layer.groups[1].rules[0];
    EXPECT_FALSE(plants.stop);
    EXPECT_FLOAT_EQ(plants.chance, 0.3f);
    EXPECT_EQ(plants.jitterMinX, -2);
    EXPECT_EQ(plants.jitterMaxX, 2);
    EXPECT_TRUE(plants.noise.enabled);
    EXPECT_EQ(plants.noise.octaves, 2);
    const TileRuleStamp& stamp = layer.groups[1].rules[1].stamps[0];
    ASSERT_EQ(stamp.width, 2);
    ASSERT_EQ(stamp.height, 2);
    // rows are top first in the JSON, bottom first in memory
    EXPECT_EQ(stamp.at(0, 0).id, 22);
    EXPECT_EQ(stamp.at(1, 1).id, 11);
    EXPECT_EQ(layer.groups[1].rules[1].every.x, 3);
}

// R14, §6.2: . Name !Name #Group !#Group * _
TEST(TileRules, EveryTokenReadsAndWritesBack){
    const TileRulesData data = rulesParsed(rulesDoc(R"({"id": 1, "salt": 5, "pattern": [". Solid !Solid", "#Ground !#Ground *", "_ Water !Water"], "tiles": [0]})"));
    const TilePattern& pattern = data.layers[0].groups[0].rules[0].pattern;
    ASSERT_EQ(pattern.side, 3);
    const TilePatternKind kinds[9] = {TilePatternKind::Ignore, TilePatternKind::Value, TilePatternKind::NotValue, TilePatternKind::Group, TilePatternKind::NotGroup,
                                      TilePatternKind::Any, TilePatternKind::Empty, TilePatternKind::Value, TilePatternKind::NotValue};
    for (int i = 0; i < 9; i++)
        EXPECT_EQ(pattern.cells[(size_t)i].kind, kinds[i]) << i;
    EXPECT_EQ(pattern.cells[1].value, 1);
    EXPECT_EQ(pattern.cells[8].value, 2);
    EXPECT_EQ(pattern.cells[3].group, "Ground");
    EXPECT_NE(tilerules::write(data).find(R"("pattern": [". Solid !Solid", "#Ground !#Ground *", "_ Water !Water"])"), std::string::npos);
    // the offsets: row 0 is the top (y + 1), column 0 the left (x - 1)
    EXPECT_EQ(pattern.offsetX(0), -1);
    EXPECT_EQ(pattern.offsetY(0), 1);
}

// R14: stored trimmed of all-ignore outer rings; renaming a value keeps the pattern (stored by number)
TEST(TileRules, PatternsAreStoredTrimmed){
    TileRulesData data = rulesParsed(rulesDoc(R"({"id": 1, "salt": 5, "tiles": [0], "pattern": [". . . . .", ". . _ . .", ". . Solid . .", ". . . . .", ". . . . ."]},
                                                {"id": 2, "salt": 6, "tiles": [0], "pattern": [". . .", ". . .", ". . ."]})"));
    EXPECT_EQ(data.layers[0].groups[0].rules[0].pattern.side, 3);
    EXPECT_EQ(data.layers[0].groups[0].rules[1].pattern.side, 1);
    data.values[0].name = "Rock";
    const std::string text = tilerules::write(data);
    EXPECT_NE(text.find(R"("pattern": [". _ .", ". Rock .", ". . ."])"), std::string::npos);
    EXPECT_NE(text.find(R"("pattern": ["."])"), std::string::npos);
}

// R12, R13: omitted keys take their defaults, and keys at their defaults are not written
TEST(TileRules, OmittedKeysTakeTheirDefaults){
    const TileRulesData data = rulesParsed(rulesDoc(R"({"id": 1, "salt": 7, "pattern": ["Solid"], "tiles": [4]})"));
    const TileRuleGroup& group = data.layers[0].groups[0];
    EXPECT_TRUE(group.enabled);
    EXPECT_FALSE(group.optional);
    const TileRule& rule = group.rules[0];
    EXPECT_TRUE(rule.enabled);
    EXPECT_TRUE(rule.stop);
    EXPECT_EQ(rule.mirror, TileRuleMirror::None);
    EXPECT_FALSE(rule.rotate);
    EXPECT_EQ(rule.chance, 1.0f);
    EXPECT_EQ(rule.alpha, 1.0f);
    EXPECT_FALSE(rule.noise.enabled);
    EXPECT_TRUE(rule.every.isDefault());
    EXPECT_EQ(rule.checker, TileRuleChecker::None);
    EXPECT_EQ(rule.outside.mode, TileOutside::Mode::Inherit);
    EXPECT_EQ(rule.tiles[0].weight, 1.0f);
    EXPECT_EQ(data.layers[0].outside.mode, TileOutside::Mode::Extend);
    EXPECT_EQ(data.values[0].collision, TileValueCollision::None);
    EXPECT_EQ(data.values[0].color, "#ffffff");
    EXPECT_NE(tilerules::write(data).find(R"({"id": 1, "salt": 7, "pattern": ["Solid"], "tiles": [4]})"), std::string::npos);
}

// R13, R15, R18, R21: the optional keys read back as written
TEST(TileRules, OptionalKeysRoundTrip){
    const TileRulesData data = rulesParsed(rulesDoc(R"({"id": 1, "salt": 7, "name": "Grass top", "enabled": false, "pattern": ["Solid"], "stop": false, "mirror": "xy", "rotate": true,
        "tiles": [4], "every": {"x": 2, "y": 3, "offset_x": -1, "offset_y": 4}, "checker": "columns", "offset": [3, -2], "alpha": 0.5, "outside": "Water"})"));
    const TileRule& rule = data.layers[0].groups[0].rules[0];
    EXPECT_EQ(rule.mirror, TileRuleMirror::XY);
    EXPECT_TRUE(rule.rotate);
    EXPECT_EQ(rule.every.offsetX, -1);
    EXPECT_EQ(rule.checker, TileRuleChecker::Columns);
    EXPECT_EQ(rule.offsetY, -2);
    EXPECT_EQ(rule.outside.mode, TileOutside::Mode::Value);
    EXPECT_EQ(rule.outside.value, 2);
    TileRulesData again;
    std::vector<TilesetProblem> problems;
    ASSERT_TRUE(tilerules::parse(tilerules::write(data), again, problems));
    EXPECT_TRUE(again == data);
    EXPECT_EQ(tilerules::write(again), tilerules::write(data));
}

// R32: an unknown value name cannot be held, so the document is refused, typed, with the fix
TEST(TileRules, AnUnknownValueIsRefusedWithItsFix){
    TileRulesData data;
    std::vector<TilesetProblem> problems;
    EXPECT_FALSE(tilerules::parse(rulesDoc(R"({"id": 1, "salt": 5, "pattern": ["Lava"], "tiles": [0]})"), data, problems));
    std::string fix;
    ASSERT_TRUE(rulesHasProblem(problems, "unknown_value", &fix));
    EXPECT_NE(fix.find("Solid"), std::string::npos) << fix;
    problems.clear();
    EXPECT_FALSE(tilerules::parse(rulesDoc(R"({"id": 1, "salt": 5, "pattern": ["Solid"], "tiles": [0], "outside": "Lava"})"), data, problems));
    EXPECT_TRUE(rulesHasProblem(problems, "unknown_value"));
    // a value deleted under a pattern
    TileRulesData kept = rulesParsed(rulesDoc(R"({"id": 1, "salt": 5, "pattern": ["Water"], "tiles": [0]})"));
    kept.removeValue(2);
    EXPECT_TRUE(rulesHasProblem(rulesValidated(kept), "unknown_value"));
}

TEST(TileRules, AnUnknownGroupIsReportedWithItsFix){
    const TileRulesData data = rulesParsed(rulesDoc(R"({"id": 1, "salt": 5, "pattern": ["#Liquid"], "tiles": [0]})"));
    std::string fix;
    ASSERT_TRUE(rulesHasProblem(rulesValidated(data), "unknown_group", &fix));
    EXPECT_FALSE(fix.empty());
}

// R32: a pattern that is not an odd square of side <= 9
TEST(TileRules, AnInvalidPatternIsRefusedWithItsFix){
    for (const char* pattern : {R"([". .", ". ."])", R"([". . .", ". .", ". . ."])", R"([])",
                                R"([". . . . . . . . . . .", ". . . . . . . . . . .", ". . . . . . . . . . .", ". . . . . . . . . . .", ". . . . . . . . . . .", ". . . . . . . . . . .", ". . . . . . . . . . .", ". . . . . . . . . . .", ". . . . . . . . . . .", ". . . . . . . . . . .", ". . . . . . . . . . ."])"}){
        TileRulesData data;
        std::vector<TilesetProblem> problems;
        EXPECT_FALSE(tilerules::parse(rulesDoc(std::string(R"({"id": 1, "salt": 5, "tiles": [0], "pattern": )") + pattern + "}"), data, problems)) << pattern;
        std::string fix;
        EXPECT_TRUE(rulesHasProblem(problems, "invalid_pattern", &fix)) << pattern;
        EXPECT_FALSE(fix.empty());
    }
    // one built in memory
    TileRulesData data = rulesParsed(rulesDoc(R"({"id": 1, "salt": 5, "pattern": ["Solid"], "tiles": [0]})"));
    data.layers[0].groups[0].rules[0].pattern.side = 2;
    EXPECT_TRUE(rulesHasProblem(rulesValidated(data), "invalid_pattern"));
}

TEST(TileRules, ARuleWithNoTilesIsReportedWithItsFix){
    const TileRulesData data = rulesParsed(rulesDoc(R"({"id": 1, "salt": 5, "pattern": ["Solid"]})"));
    std::string fix;
    ASSERT_TRUE(rulesHasProblem(rulesValidated(data), "no_tiles", &fix));
    EXPECT_NE(fix.find("tiles"), std::string::npos);
}

// R32: duplicate names (values, groups of a rule layer, rule layers) and ids
TEST(TileRules, DuplicatesAreReportedWithTheirFix){
    TileRulesData data = rulesParsed(rulesDoc(R"({"id": 1, "salt": 5, "pattern": ["Solid"], "tiles": [0]}, {"id": 1, "salt": 6, "pattern": ["Solid"], "tiles": [0]})",
                                              R"(, {"value": 3, "name": "Solid"})"));
    std::vector<TilesetProblem> problems = rulesValidated(data);
    std::string fix;
    EXPECT_TRUE(rulesHasProblem(problems, "duplicate_id", &fix));
    EXPECT_NE(fix.find("salt"), std::string::npos);
    EXPECT_TRUE(rulesHasProblem(problems, "duplicate_name"));
    data.values.pop_back();
    data.layers[0].groups.push_back(data.layers[0].groups[0]);
    data.layers[0].groups[1].rules.clear();
    EXPECT_TRUE(rulesHasProblem(rulesValidated(data), "duplicate_name"));
    data.layers[0].groups.pop_back();
    data.layers.push_back(data.layers[0]);
    data.layers[1].groups.clear();
    EXPECT_TRUE(rulesHasProblem(rulesValidated(data), "duplicate_name"));
}

// R1, R32: values are 1 to 254 and their names identifiers
TEST(TileRules, ValuesOutsideTheRangeAreReportedWithTheirFix){
    for (int bad : {0, 255, -3}){
        TileRulesData data = rulesParsed(rulesDoc(""));
        data.values[1].value = bad;
        std::string fix;
        EXPECT_TRUE(rulesHasProblem(rulesValidated(data), "invalid_value", &fix)) << bad;
        EXPECT_NE(fix.find("254"), std::string::npos);
    }
    TileRulesData data = rulesParsed(rulesDoc(""));
    data.values[1].name = "deep water";
    EXPECT_TRUE(rulesHasProblem(rulesValidated(data), "invalid_name"));
    data.values[1].name = "empty";
    EXPECT_TRUE(rulesHasProblem(rulesValidated(data), "invalid_name"));
}

// R32, R20: tile ids and names must be in the rule layer's tileset; names are stored by id
TEST(TileRules, TilesTheTilesetLacksAreReportedAndNamesResolveToIds){
    TilesetData tileset;
    tileset.addTile(0, 0, 0);
    tileset.addTile(0, 1, 0).name = "fern_a";
    TileRulesData data = rulesParsed(rulesDoc(R"({"id": 1, "salt": 5, "pattern": ["Solid"], "tiles": ["fern_a", 7]},
                                                {"id": 2, "salt": 6, "pattern": ["Solid"], "stamps": [{"tiles": [["nope", null]], "anchor": [0, 0]}]})"));
    EXPECT_TRUE(tilerules::hasTileNames(data, 0));
    std::vector<TilesetProblem> unresolved = rulesValidated(data);
    EXPECT_TRUE(rulesHasProblem(unresolved, "missing_tile")) << "a name never resolved";

    std::vector<TilesetProblem> problems;
    EXPECT_EQ(tilerules::resolveTileNames(data, 0, tileset, problems), 1u);
    ASSERT_EQ(problems.size(), 1u);
    EXPECT_EQ(problems[0].kind, "missing_tile");
    EXPECT_EQ(data.layers[0].groups[0].rules[0].tiles[0].tile.id, 1);
    EXPECT_NE(tilerules::write(data).find(R"("tiles": [1, 7])"), std::string::npos);

    const std::vector<const TilesetData*> tilesets = {&tileset};
    size_t missing = 0;
    for (const TilesetProblem& problem : rulesValidated(data, &tilesets))
        missing += problem.kind == "missing_tile";
    EXPECT_EQ(missing, 2u) << "id 7 and the name nope";
}

// R1, R13: numbers and ids are never reused, through deletes and a save
TEST(TileRules, IdsAndValuesAreNeverReusedAfterDeletes){
    TileRulesData data = rulesParsed(rulesDoc(R"({"id": 1, "salt": 5, "pattern": ["Solid"], "tiles": [0]})"));
    EXPECT_EQ(data.nextValue, 3);
    TileValueDef* lava = data.addValue("Lava");
    ASSERT_TRUE(lava);
    EXPECT_EQ(lava->value, 3);
    ASSERT_TRUE(data.removeValue(3));
    EXPECT_EQ(data.addValue("Magma")->value, 4);
    ASSERT_TRUE(data.removeValue(4));
    TileRule* rule = data.addRule(0, 0, 77);
    ASSERT_TRUE(rule);
    EXPECT_EQ(rule->id, 100);
    ASSERT_TRUE(data.removeRule(100));

    TileRulesData saved;
    std::vector<TilesetProblem> problems;
    ASSERT_TRUE(tilerules::parse(tilerules::write(data), saved, problems));
    EXPECT_EQ(saved.addValue("Ice")->value, 5);
    EXPECT_EQ(saved.addRule(0, 0, 78)->id, 101);
    // a hand-edited next_value below a value present is raised, with a warning
    problems.clear();
    TileRulesData raised;
    ASSERT_TRUE(tilerules::parse(R"({"version": 1, "next_value": 1, "next_id": 0, "values": [{"value": 9, "name": "A"}], "layers": [{"name": "L", "groups": [{"name": "G", "rules": [{"id": 40, "salt": 1, "pattern": ["A"], "tiles": [0]}]}]}]})", raised, problems));
    EXPECT_EQ(raised.nextValue, 10);
    EXPECT_EQ(raised.nextId, 41);
    EXPECT_GE(problems.size(), 2u);
}

// R19: a duplicate gets a new id and a new salt; a rule written without a salt gets one once
TEST(TileRules, DuplicatesTakeANewIdAndSaltAndMissingSaltsAreDerivedOnce){
    std::vector<TilesetProblem> problems;
    TileRulesData data = rulesParsed(rulesDoc(R"({"pattern": ["Solid"], "tiles": [0]}, {"id": 7, "pattern": ["Solid"], "tiles": [1]})"), &problems);
    const std::vector<TileRule>& rules = data.layers[0].groups[0].rules;
    EXPECT_EQ(rules[0].id, 100) << "a missing id comes from next_id";
    EXPECT_EQ(rules[1].id, 7);
    EXPECT_EQ(rules[0].salt, tilerules::derivedSalt(100));
    EXPECT_EQ(rules[1].salt, tilerules::derivedSalt(7));
    EXPECT_TRUE(rulesHasProblem(problems, "parse"));
    TileRule* copy = data.duplicateRule(7, 123456u);
    ASSERT_TRUE(copy);
    EXPECT_EQ(copy->id, 101);
    EXPECT_EQ(copy->salt, 123456u);
    EXPECT_EQ(data.layers[0].groups[0].rules[2].id, 101) << "inserted after its source";
    // once written, the derived salt is the rule's own: it no longer follows the id
    TileRulesData saved = rulesParsed(tilerules::write(data));
    saved.layers[0].groups[0].rules[0].id = 500;
    saved.nextId = 501;
    EXPECT_EQ(saved.layers[0].groups[0].rules[0].salt, tilerules::derivedSalt(100));
}

TEST(TileRules, MalformedJsonAndUnknownKeysAreReported){
    TileRulesData data;
    std::vector<TilesetProblem> problems;
    EXPECT_FALSE(tilerules::parse("{\n\"version\": 1,\n\"values\": [\n", data, problems));
    ASSERT_FALSE(problems.empty());
    EXPECT_EQ(problems.back().kind, "parse");
    problems.clear();
    EXPECT_FALSE(tilerules::parse(R"({"version": 2})", data, problems));
    problems.clear();
    EXPECT_TRUE(tilerules::parse(R"({"version": 1, "colour": 3})", data, problems));
    ASSERT_EQ(problems.size(), 1u);
    EXPECT_EQ(problems[0].field, "colour");
}

// R139: saveFile writes the bytes of write() through the atomic writer
TEST(TileRules, SaveFileWritesTheDocument){
    jasperengine::test::TestTempDir dir("tilerules-save");
    const TileRulesData data = rulesParsed(kCanonical);
    std::string error;
    const std::filesystem::path file = dir.path() / "levels" / "cave.tilerules";
    ASSERT_TRUE(tilerules::saveFile(file, data, error)) << error;
    std::ifstream in(file, std::ios::binary);
    std::stringstream text;
    text << in.rdbuf();
    EXPECT_EQ(text.str(), kCanonical);
}

// R10, R33: the pool loads a file once, resolves its tile names against the rule layer's tileset,
// and reloads after invalidate
TEST(TileRulesPool, LoadsCachesResolvesNamesAndReloads){
    jasperengine::test::TestTempDir dir("tilerules-pool");
    TilesetData tileset;
    tileset.addTile(0, 0, 0);
    tileset.addTile(0, 1, 0).name = "grass";
    {
        std::ofstream out(dir.path() / "t.tileset", std::ios::binary);
        out << tileset::write(tileset);
    }
    const std::string tilesetPath = (dir.path() / "t.tileset").generic_string();
    const std::string rulesPath = (dir.path() / "r.tilerules").generic_string();
    const auto writeRules = [&](const std::string& tile){
        std::ofstream out(rulesPath, std::ios::binary);
        out << R"({"version": 1, "values": [{"value": 1, "name": "Solid"}], "layers": [{"name": "Walls", "tileset": ")" << tilesetPath
            << R"(", "groups": [{"name": "G", "rules": [{"id": 0, "salt": 1, "pattern": ["Solid"], "tiles": [)" << tile << "]}]}]}]}";
    };
    writeRules("\"grass\"");
    const uint64_t before = TileRulesPool::revision();
    const std::shared_ptr<const TileRulesRuntime> first = TileRulesPool::get(rulesPath);
    ASSERT_TRUE(first);
    EXPECT_GT(TileRulesPool::revision(), before);
    EXPECT_EQ(first->data->layers[0].groups[0].rules[0].tiles[0].tile.id, 1);
    EXPECT_EQ(TileRulesPool::get(rulesPath), first) << "cached";
    EXPECT_EQ(TileRulesPool::find(rulesPath), first);

    writeRules("0");
    EXPECT_EQ(TileRulesPool::get(rulesPath), first) << "until the editor invalidates it";
    TileRulesPool::invalidate(rulesPath);
    const std::shared_ptr<const TileRulesRuntime> second = TileRulesPool::get(rulesPath);
    ASSERT_TRUE(second);
    EXPECT_EQ(second->data->layers[0].groups[0].rules[0].tiles[0].tile.id, 0);
    EXPECT_GT(second->generation, first->generation);

    // a name the tileset lacks stays a name, with a warning; a broken file fails with its error
    writeRules("\"nope\"");
    TileRulesPool::invalidate(rulesPath);
    const std::shared_ptr<const TileRulesRuntime> third = TileRulesPool::get(rulesPath);
    ASSERT_TRUE(third);
    EXPECT_FALSE(third->warnings.empty());
    {
        std::ofstream out(rulesPath, std::ios::binary);
        out << "{";
    }
    TileRulesPool::invalidate(rulesPath);
    EXPECT_FALSE(TileRulesPool::get(rulesPath));
    EXPECT_FALSE(TileRulesPool::lastError(rulesPath).empty());
    TileRulesPool::invalidate(rulesPath);
    TilesetPool::invalidate(tilesetPath);
}

}  // namespace TileRulesTest_cpp
