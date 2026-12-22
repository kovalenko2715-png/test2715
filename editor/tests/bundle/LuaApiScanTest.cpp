// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// What a Lua file records in a bundle manifest (docs/specs/content-bundles.md R20, R21, AC7): the
// names it uses from each module it requires, the names its returned table exports or why they
// are open, `---@compat` and `---@single_copy`, and the properties an attached script declares.
// The fixtures are small synthetic scripts in the shapes of a real ported game's scripts.

#include "bundle/LuaApiScan.h"
#include "bundle/LuaPathPatterns.h"
#include "script/ScriptProperty.h"
#include "util/ScriptParser.h"
#include "StreamSchema.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <map>
#include <sstream>
#include <string>
#include <vector>

namespace LuaApiScanTest_cpp {

using namespace jasperengine;
using namespace jasperengine::editor;

using Names = std::vector<std::string>;

// module -> the names used from it
std::map<std::string, Names> usesOf(const LuaApiScan& scan) {
    std::map<std::string, Names> uses;
    for (const LuaModuleUse& use : scan.uses) uses[use.module] = use.names;
    return uses;
}

bool hasNote(const LuaApiScan& scan, const std::string& what) {
    return std::any_of(scan.unfollowed.begin(), scan.unfollowed.end(), [&](const LuaUnfollowed& note) { return note.what == what; });
}

TEST(LuaApiScan, UsesEveryFormOfReadingARequiredModule) {
    const LuaApiScan scan = scanLuaApi(
        "local M = require(\"a.b\")\n"
        "local N = require \"c\"\n"
        "G = require('g.h')\n"
        "local f = require(\"z\").f\n"
        "local x = require('x.y').name\n"
        "require('only.required')\n"
        "M.name = M.name or 1\n"            // the assignment is no use, the read is
        "M.call(1)\n"
        "M:method()\n"
        "local v = M[\"lit\"]\n"
        "M.tree.leaf = 2\n"                 // reads `tree`
        "N.x()\n"
        "G.y()\n"
        "require('z'):m()\n");
    ASSERT_TRUE(scan.parsed);
    EXPECT_EQ(usesOf(scan), (std::map<std::string, Names>{{"a.b", {"call", "lit", "method", "name", "tree"}},
                                                          {"c", {"x"}},
                                                          {"g.h", {"y"}},
                                                          {"only.required", {}},
                                                          {"x.y", {"name"}},
                                                          {"z", {"f", "m"}}}));
    EXPECT_TRUE(scan.unfollowed.empty()) << scan.unfollowed[0].what;
    ASSERT_EQ(scan.uses.size(), 6u);
    EXPECT_EQ(scan.uses[0].path, "a/b.lua");
    EXPECT_EQ(scan.uses[0].line, 1u);
    EXPECT_EQ(luaModuleCandidates("shared.Economy"), (Names{"shared/Economy.lua", "lua/shared/Economy.lua"}));
}

TEST(LuaApiScan, FollowsAPlainAliasOfAModule) {
    const LuaApiScan scan = scanLuaApi(
        "local Economy = require('shared.Economy')\n"
        "local E = Economy\n"
        "local F = E\n"
        "F.viaTwoAliases()\n"
        "E.viaAlias()\n");
    EXPECT_EQ(usesOf(scan), (std::map<std::string, Names>{{"shared.Economy", {"viaAlias", "viaTwoAliases"}}}));
    EXPECT_TRUE(scan.unfollowed.empty());
}

TEST(LuaApiScan, RespectsScopesAndShadowing) {
    const LuaApiScan scan = scanLuaApi(
        "local M = require('m')\n"
        "local function f(M) return M.param end\n"      // a parameter
        "do\n"
        "  local M = {}\n"                              // a table of its own
        "  M.inner = 1\n"
        "  print(M.notAUse)\n"
        "end\n"
        "for _, M in ipairs({}) do print(M.loop) end\n"
        "M.outer()\n"
        "local require = function() return {} end\n"
        "local R = require('r')\n"                      // not the global require
        "R.never()\n");
    EXPECT_EQ(usesOf(scan), (std::map<std::string, Names>{{"m", {"outer"}}}));
}

TEST(LuaApiScan, AddsNothingWhereTheModuleEscapes) {
    const LuaApiScan scan = scanLuaApi(
        "local ok, P = pcall(require, 'p')\n"
        "P.hidden()\n"
        "local Q = require('q')\n"
        "Q.direct()\n"
        "helper(Q)\n"
        "local key = 'k'\n"
        "local v = Q[key]\n"
        "local R = require('r')\n"
        "R = R or {}\n"
        "R.reassigned()\n"
        "local games = require('games.' .. id)\n"
        "games.dynamic()\n");
    ASSERT_TRUE(scan.parsed);
    // q keeps the names read directly; p, the reassigned r and the computed module give none
    EXPECT_EQ(usesOf(scan), (std::map<std::string, Names>{{"q", {"direct"}}, {"r", {}}}));
    EXPECT_EQ(scan.dynamicRequires, std::vector<uint32_t>{11});
    EXPECT_TRUE(hasNote(scan, "require used as a value"));
    EXPECT_TRUE(hasNote(scan, "a module passed on or stored"));
    EXPECT_TRUE(hasNote(scan, "a module indexed with a computed key"));
    EXPECT_TRUE(hasNote(scan, "a module kept in a local that is assigned again"));
    EXPECT_TRUE(hasNote(scan, "a require of a computed module name"));
}

TEST(LuaApiScan, ExportsWhatTheReturnedTableDefines) {
    const LuaApiScan scan = scanLuaApi(
        "local Events = require('shared.Events')\n"
        "local Economy = { MONEY = 'Money', ['GARDEN'] = 'Garden', [1] = 'first', helper = function() end }\n"
        "Economy.DEFAULTS = { Money = 50 }\n"
        "Economy.onChanged = Events.new('Economy.onChanged')\n"
        "Economy[\"quoted\"] = true\n"
        "function Economy.get(code) return Economy.DEFAULTS[code] end\n"
        "function Economy:method() self.viaSelf = 1 end\n"
        "function Economy.init() Economy.lazy = {} end\n"
        "local Alias = Economy\n"
        "Alias.viaAlias = 2\n"
        "rawset(Economy, 'raw', 3)\n"
        "for k, v in pairs(Economy) do print(k, type(v), tostring(v)) end\n"
        "if Economy == nil or not Economy then error('x') end\n"
        "return Economy\n");
    ASSERT_TRUE(scan.parsed);
    EXPECT_FALSE(scan.exportsOpen) << scan.openReason;
    EXPECT_EQ(scan.exports, (Names{"DEFAULTS", "GARDEN", "MONEY", "get", "helper", "init", "lazy", "method", "onChanged", "quoted", "raw",
                                   "viaAlias", "viaSelf"}));

    // a table constructor returned directly: an attached script
    const LuaApiScan script = scanLuaApi(
        "return {\n"
        "    properties = { { name = 'speed', type = 'float', default = 2 } },\n"
        "    start = function(self) self.t = 0 end,\n"
        "    update = function(self, dt) end,\n"
        "}\n");
    EXPECT_FALSE(script.exportsOpen) << script.openReason;
    EXPECT_EQ(script.exports, (Names{"properties", "start", "update"}));
}

TEST(LuaApiScan, AClassModuleStaysClosed) {
    const LuaApiScan scan = scanLuaApi(
        "---@class LBullets\n"
        "local LBullets = {}\n"
        "LBullets.__index = LBullets\n"
        "function LBullets.new(n)\n"
        "    local o = setmetatable({ n = n }, LBullets)\n"
        "    local p = setmetatable({}, { __index = LBullets })\n"
        "    return o, p\n"
        "end\n"
        "function LBullets:update(dt)\n"
        "    Registry.attach(self)\n"           // an instance's self passed on: not the module
        "    setmetatable(self, nil)\n"
        "    self.t = dt\n"
        "end\n"
        "return LBullets\n");
    EXPECT_FALSE(scan.exportsOpen) << scan.openReason;
    EXPECT_EQ(scan.exports, (Names{"__index", "new", "t", "update"}));
}

TEST(LuaApiScan, ExportsAreOpenWhereTheTableCannotBeFollowed) {
    const std::vector<std::pair<std::string, std::string>> cases = {
        {"local M = {}\nfunction M.f() end\n", "the file returns nothing"},
        {"return function() end\n", "the file returns a function"},
        {"local M = {}\nreturn setmetatable(M, { __index = Base })\n", "the file returns setmetatable(...)"},
        {"local M = {}\nsetmetatable(M, { __index = Base })\nreturn M\n", "the returned table gets a metatable (line 2)"},
        {"local M = {}\nlocal k = 'x'\nM[k] = 1\nreturn M\n", "a field of the returned table is assigned through a computed key (line 3)"},
        {"local M = {}\nfunction M:f(k) self[k] = 1 end\nreturn M\n", "a field of the returned table is assigned through a computed key (line 2)"},
        {"local M = {}\nClass.extend(M)\nreturn M\n", "the returned table is passed to a function or stored (line 2)"},
        {"local M = {}\nlocal registry = { M }\nreturn M\n", "the returned table is passed to a function or stored (line 2)"},
        {"local M = {}\nOther.module = M\nreturn M\n", "the returned table is stored elsewhere (line 2)"},
        {"local M = {}\nlocal N = M\nN = nil\nreturn M\n", "the returned table is kept in a local that is assigned again (line 2)"},
        {"local M = {}\nrawset(M, key, 1)\nreturn M\n", "rawset sets a computed key of the returned table (line 2)"},
        {"local M = make()\nreturn M\n", "the file returns 'M', which is not a table constructor"},
        {"local M = {}\nM = other\nreturn M\n", "the returned 'M' is assigned again"},
        {"local M = {}\nreturn M, 2\n", "the file returns several values (line 2)"},
        {"return\n", "the file returns nothing (line 1)"},
        {"return require('shared.MathUtil')\n", "the file returns another module"},
        {"return make()\n", "the file returns the result of a call"},
        {"Global = {}\nreturn Global\n", "the file returns a global"},
        {"if x then return { a = 1 } end\nreturn { b = 2 }\n", "the file returns different values"},
        {"return { [key] = 1 }\n", "a field of the returned table has a computed key (line 1)"},
        {"return 'text'\n", "the file returns a value built at run time"},
        {"local M = {}\nreturn M\nend\n", "the file does not parse"},
    };
    for (const auto& [source, reason] : cases) {
        const LuaApiScan scan = scanLuaApi(source);
        EXPECT_TRUE(scan.exportsOpen) << source;
        EXPECT_TRUE(scan.exports.empty()) << source;
        EXPECT_EQ(scan.openReason, reason) << source;
    }
}

TEST(LuaApiScan, ReadsTheCompatAndSingleCopyAnnotations) {
    EXPECT_EQ(scanLuaApi("return {}\n").compat, 0);
    EXPECT_FALSE(scanLuaApi("return {}\n").singleCopy);

    const LuaApiScan marked = scanLuaApi("-- shared.Economy\n---@compat 3   -- getMoney() rounds now\n  ---@single_copy\nreturn {}\n");
    EXPECT_EQ(marked.compat, 3);
    EXPECT_TRUE(marked.singleCopy);
    EXPECT_TRUE(marked.diagnostics.empty());

    // not annotations: inside another comment, after code, a longer word, a string
    const LuaApiScan unmarked = scanLuaApi("-- ---@single_copy\nlocal x = 1 ---@compat 4\n---@compatible 5\n---@single_copyish\n"
                                           "local s = [[\n---@compat 6\n]]\nreturn {}\n");
    EXPECT_EQ(unmarked.compat, 0);
    EXPECT_FALSE(unmarked.singleCopy);
    EXPECT_TRUE(unmarked.diagnostics.empty());

    for (const char* malformed : {"---@compat\n", "---@compat x\n", "---@compat 2x\n", "---@compat -1\n", "---@compat 99999999999\n"}) {
        const LuaApiScan scan = scanLuaApi(std::string(malformed) + "return {}\n");
        EXPECT_EQ(scan.compat, 0) << malformed;
        ASSERT_EQ(scan.diagnostics.size(), 1u) << malformed;
        EXPECT_EQ(scan.diagnostics[0].line, 1u);
        EXPECT_NE(scan.diagnostics[0].message.find("---@compat takes a whole number"), std::string::npos);
    }
    const LuaApiScan twice = scanLuaApi("---@compat 2\n---@compat 2\n---@compat 5\nreturn {}\n");
    EXPECT_EQ(twice.compat, 2);
    ASSERT_EQ(twice.diagnostics.size(), 1u);
    EXPECT_EQ(twice.diagnostics[0].line, 3u);

    // a file that does not parse: nothing known but its annotations
    const LuaApiScan broken = scanLuaApi("---@compat 7\n---@single_copy\nlocal M = require('m')\nM.f(\nreturn M\n");
    EXPECT_FALSE(broken.parsed);
    EXPECT_EQ(broken.compat, 7);
    EXPECT_TRUE(broken.singleCopy);
    EXPECT_TRUE(broken.uses.empty());
    EXPECT_TRUE(broken.exportsOpen);
    ASSERT_EQ(broken.diagnostics.size(), 1u);
    EXPECT_EQ(broken.diagnostics[0].line, 5u);
}

TEST(LuaApiScan, ReadsTheShapesOfAPortedGame) {
    // an attached script (a module table with properties and methods) that requires shared modules
    const LuaApiScan hud = scanLuaApi(
        "-- AHud: the HUD (a comment that names require(\"not.a.module\"))\n"
        "---@class AHud : ScriptInstance\n"
        "local AHud = { properties = {} }\n"
        "\n"
        "local AGame = require(\"a.AGame\")\n"
        "local Minigame = require(\"shared.Minigame\")\n"
        "local UIKit = require(\"shared.ui.UIKit\")\n"
        "local Audio = require(\"shared.Audio\")\n"
        "local SFX_CUE = \"MonsterTruckHunter/SFX/checkpoint.ogg\"\n"
        "local PX = {}\n"
        "for i = 0, 264 do PX[i] = i .. \"px\" end\n"
        "local function cue() Audio.playOneShot(SFX_CUE, 0.5, 1.3) end\n"
        "function AHud:start()\n"
        "    self.game = AGame.I\n"
        "    self.coin = UIKit.sprite(\"/Textures/GamePowerups.png\", 2048, 2048, 1024, 1536, 512, 512)\n"
        "    Minigame.onScore:on(function(n) cue() end)\n"
        "end\n"
        "function AHud:update(dt) end\n"
        "return AHud\n");
    ASSERT_TRUE(hud.parsed) << hud.diagnostics[0].message;
    EXPECT_EQ(usesOf(hud), (std::map<std::string, Names>{{"a.AGame", {"I"}},
                                                         {"shared.Audio", {"playOneShot"}},
                                                         {"shared.Minigame", {"onScore"}},
                                                         {"shared.ui.UIKit", {"sprite"}}}));
    EXPECT_FALSE(hud.exportsOpen) << hud.openReason;
    EXPECT_EQ(hud.exports, (Names{"coin", "game", "properties", "start", "update"}));

    // a data module: a table of rows returned whole
    const LuaApiScan data = scanLuaApi(
        "local UIKit = require(\"shared.ui.UIKit\")\n"
        "local function thumb(x, y) return UIKit.sprite(\"/Textures/GameThumbnails.png\", 2048, 2048, x, y, 256, 256) end\n"
        "local MenuData = {}\n"
        "MenuData.TILES = {\n"
        "    { name = \"AQUA MOTOR\", scene = 1, thumb = thumb(0, 1792) },\n"
        "    { name = \"EVENT HORIZON\", scene = 5, thumb = \"/Textures/E/icon.png\" },\n"
        "}\n"
        "return MenuData\n");
    EXPECT_EQ(usesOf(data), (std::map<std::string, Names>{{"shared.ui.UIKit", {"sprite"}}}));
    EXPECT_EQ(data.exports, Names{"TILES"});
}

TEST(LuaApiScan, DeclaredPropertiesHaveAStableKind) {
    ScriptProperty speed;
    speed.name = "speed";
    speed.type = ScriptPropertyType::Float;
    ScriptProperty icons;
    icons.name = "icons";
    icons.type = ScriptPropertyType::List;
    icons.elementType = ScriptPropertyType::Asset;
    icons.assetType = "texture";
    ScriptProperty model;
    model.name = "model";
    model.type = ScriptPropertyType::Asset;
    model.assetType = "model";
    ScriptProperty anyAsset;
    anyAsset.name = "any";
    anyAsset.type = ScriptPropertyType::Asset;
    ScriptProperty counts;
    counts.name = "counts";
    counts.type = ScriptPropertyType::List;
    counts.elementType = ScriptPropertyType::Int;
    const std::vector<DeclaredScriptProperty> declared = declaredScriptProperties({speed, icons, model, anyAsset, counts});
    ASSERT_EQ(declared.size(), 5u);
    EXPECT_EQ(declared[0].name, "speed");
    EXPECT_EQ(declared[0].kind, "Float");
    EXPECT_EQ(declared[1].kind, "List:Asset:texture");
    EXPECT_EQ(declared[2].kind, "Asset:model");
    EXPECT_EQ(declared[3].kind, "Asset");
    EXPECT_EQ(declared[4].kind, "List:Int");

    // the names are the scene file's, which the manifest compares against
    for (int type = static_cast<int>(ScriptPropertyType::Bool); type <= static_cast<int>(ScriptPropertyType::Enum); type++) {
        ScriptProperty property;
        property.type = static_cast<ScriptPropertyType>(type);
        if (property.type == ScriptPropertyType::List) continue;
        EXPECT_EQ(scriptPropertyKind(property), StreamSchema::scriptPropertyType().toString(property.type)) << type;
    }

    // from the editor's C++ script parser
    const std::vector<ScriptProperty> parsed = ScriptParser::parseScriptPropertiesFromString(
        "class Hero : public ScriptBase {\npublic:\n    DPROPERTY(\"Speed\") float speed = 2.0f;\n    DPROPERTY(\"Target\") Vector3 target;\n};\n");
    const std::vector<DeclaredScriptProperty> fromHeader = declaredScriptProperties(parsed);
    ASSERT_EQ(fromHeader.size(), 2u);
    EXPECT_EQ(fromHeader[0].name, "speed");
    EXPECT_EQ(fromHeader[0].kind, "Float");
    EXPECT_EQ(fromHeader[1].name, "target");
    EXPECT_EQ(fromHeader[1].kind, "Vector3");
}

// Opt-in: the coverage of the analysers on a real project's scripts, printed for the export's
// maintainers. JASPER_LUA_SCAN_DIR=<scripts folder>, run with --gtest_also_run_disabled_tests.
TEST(LuaApiScan, DISABLED_ReportsCoverageOfAScriptsFolder) {
    const char* folder = std::getenv("JASPER_LUA_SCAN_DIR");
    ASSERT_TRUE(folder && *folder) << "set JASPER_LUA_SCAN_DIR";
    std::vector<std::filesystem::path> files;
    for (const auto& entry : std::filesystem::recursive_directory_iterator(folder)) {
        if (entry.is_regular_file() && entry.path().extension() == ".lua") files.push_back(entry.path());
    }
    std::sort(files.begin(), files.end());
    ASSERT_FALSE(files.empty());

    size_t bytes = 0, parsed = 0, closed = 0, open = 0, uses = 0, names = 0, compat = 0, single = 0, fixed = 0, patterns = 0, unresolved = 0;
    std::map<std::string, size_t> openReasons, unfollowed, unresolvedGlobs, patternGlobs;
    std::vector<std::string> failures;
    double ms = 0.0;
    for (const std::filesystem::path& path : files) {
        std::ifstream in(path, std::ios::binary);
        std::stringstream buffer;
        buffer << in.rdbuf();
        const std::string source = buffer.str();
        bytes += source.size();
        const auto start = std::chrono::steady_clock::now();
        const LuaAstTree tree = parseLuaAst(source);
        const LuaApiScan api = scanLuaApi(tree);
        const LuaPathScan paths = scanLuaPaths(tree);
        ms += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
        const std::string name = std::filesystem::relative(path, folder).generic_string();
        if (!tree.parsed) {
            failures.push_back(name + ":" + std::to_string(tree.diagnostics[0].line) + ": " + tree.diagnostics[0].message);
            continue;
        }
        parsed++;
        (api.exportsOpen ? open : closed)++;
        if (api.exportsOpen) openReasons[api.openReason.substr(0, api.openReason.find(" (line"))]++;
        for (const LuaModuleUse& use : api.uses) names += use.names.size();
        uses += api.uses.size();
        for (const LuaUnfollowed& note : api.unfollowed) unfollowed[note.what]++;
        compat += api.compat != 0;
        single += api.singleCopy;
        fixed += paths.fixed.size();
        patterns += paths.patterns.size();
        unresolved += paths.unresolved.size();
        for (const LuaPathPattern& pattern : paths.patterns) patternGlobs[pattern.glob]++;
        for (const LuaPathPattern& pattern : paths.unresolved) unresolvedGlobs[name + ":" + std::to_string(pattern.line) + " " + pattern.glob]++;
    }
    auto top = [](const std::map<std::string, size_t>& counts, size_t limit) {
        std::vector<std::pair<size_t, std::string>> sorted;
        for (const auto& [text, count] : counts) sorted.push_back({count, text});
        std::sort(sorted.begin(), sorted.end(), [](const auto& a, const auto& b) { return a.first != b.first ? a.first > b.first : a.second < b.second; });
        if (sorted.size() > limit) sorted.resize(limit);
        return sorted;
    };
    std::printf("[coverage] %zu files, %.1f MB, scanned in %.0f ms; %zu parse, %zu do not\n", files.size(), static_cast<double>(bytes) / 1048576.0, ms,
                parsed, files.size() - parsed);
    for (const std::string& failure : failures) std::printf("[coverage]   does not parse: %s\n", failure.c_str());
    std::printf("[coverage] exports: %zu closed, %zu open; uses: %zu modules, %zu names; %zu files with ---@compat, %zu ---@single_copy\n", closed,
                open, uses, names, compat, single);
    for (const auto& [count, text] : top(openReasons, 10)) std::printf("[coverage]   open %4zu  %s\n", count, text.c_str());
    for (const auto& [count, text] : top(unfollowed, 10)) std::printf("[coverage]   unfollowed %4zu  %s\n", count, text.c_str());
    std::printf("[coverage] paths: %zu literals, %zu patterns (%zu distinct), %zu unresolved\n", fixed, patterns, patternGlobs.size(), unresolved);
    for (const auto& [count, text] : top(patternGlobs, 25)) std::printf("[coverage]   pattern %4zu  %s\n", count, text.c_str());
    for (const auto& [count, text] : top(unresolvedGlobs, 60)) std::printf("[coverage]   unresolved  %s\n", text.c_str());
}

}
