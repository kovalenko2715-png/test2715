// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// The paths a Lua script names (docs/specs/content-bundles.md R4, R5, AC4): its literals, paths
// built from constants, globs of the paths built at run time, and the built paths that would
// match everything (W-BUNDLE-PATH-UNRESOLVED), each with its line. The fixtures are small
// synthetic scripts in the shapes of a real ported game's scripts.

#include "bundle/LuaPathPatterns.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <string>
#include <utility>
#include <vector>

namespace LuaPathPatternsTest_cpp {

using namespace jasperengine::editor;

using Lined = std::vector<std::pair<std::string, uint32_t>>;

Lined globs(const std::vector<LuaPathPattern>& patterns) {
    Lined found;
    for (const LuaPathPattern& pattern : patterns) found.push_back({pattern.glob, pattern.line});
    return found;
}

bool hasFixed(const LuaPathScan& scan, const std::string& text, uint32_t line) {
    return std::any_of(scan.fixed.begin(), scan.fixed.end(), [&](const LuaPathLiteral& literal) { return literal.text == text && literal.line == line; });
}

TEST(LuaPathPatterns, BuildsGlobsFromConcatenationsAndFormats) {
    const LuaPathScan scan = scanLuaPaths(
        "local hat = load(\"Models/Hats/\" .. name .. \".glb\")\n"
        "local music = string.format(\"Audio/Music/%s.ogg\", id)\n"
        "local level = (\"Levels/%03d/map.json\"):format(n)\n"
        "local fmt = string.format\n"
        "local sfx = fmt(\"Sfx/%s_%%d.wav\", kind)\n"
        "local sky = self.sky:setTexture(\"MonsterTruckHunter/Sprites/sky_\" .. b .. \".png\")\n"
        "local icon = \"/MonsterTruckHunter/ui/\" .. k .. \".png\"\n"
        "local page = \"asset://ui/pages/\" .. n\n"
        "local data = 'lua://data/' .. n .. '.lua'\n"
        "local hats =\n"
        "    \"Models/\"\n"
        "    .. folder .. \"/\" .. n .. \".glb\"\n"
        "local UI = \"/ui/hud/\"\n"
        "style(\"heart\", 'url(\"' .. UI .. (on and \"heart.png\" or \"heart_black.png\") .. '\")')\n"
        "style(\"track\", 'url(\"/ui/c/tracks/' .. id .. '.png\")')\n");
    ASSERT_TRUE(scan.parsed);
    ASSERT_EQ(globs(scan.patterns), (Lined{{"Models/Hats/*.glb", 1},
                                           {"Audio/Music/*.ogg", 2},
                                           {"Levels/*/map.json", 3},
                                           {"Sfx/*_%d.wav", 5},
                                           {"MonsterTruckHunter/Sprites/sky_*.png", 6},
                                           {"/MonsterTruckHunter/ui/*.png", 7},
                                           {"asset://ui/pages/*", 8},
                                           {"lua://data/*.lua", 9},
                                           {"Models/*/*.glb", 11},
                                           {"/ui/c/tracks/*.png", 15}}));
    EXPECT_TRUE(hasFixed(scan, "/ui/hud/heart.png", 14));
    EXPECT_TRUE(hasFixed(scan, "/ui/hud/heart_black.png", 14));
    EXPECT_TRUE(scan.unresolved.empty()) << scan.unresolved[0].glob;
    EXPECT_FALSE(scan.patterns[0].module);
}

TEST(LuaPathPatterns, ConstantsCountAsFixed) {
    const LuaPathScan scan = scanLuaPaths(
        "local SFX = \"Audio/Sfx/\"\n"
        "local DIR = \"Models/\" .. \"Hats/\"\n"
        "local P = { hats = \"Models/Hats/\", ['ui'] = \"/ui/\" }\n"
        "ROOT = \"Data/\"\n"
        "local function play(weapon)\n"
        "    Audio.playOneShot(SFX .. \"Coin.mp3\", 0.4, 1)\n"
        "    Audio.playOneShot(SFX .. (weapon == \"cannon\" and \"ShootCannon.ogg\" or \"Shoot.ogg\"), 0.8, 1)\n"
        "    load(DIR .. name .. \".glb\")\n"
        "    load(P.hats .. name)\n"
        "    load(P.ui .. 'icon_' .. n .. '.png')\n"
        "    read(ROOT .. \"levels.json\")\n"
        "    read(\"level\" .. 3 .. \".json\")\n"
        "    read(string.format(\"%s/%d.json\", ROOT, 7))\n"
        "end\n");
    ASSERT_TRUE(scan.parsed);
    EXPECT_TRUE(hasFixed(scan, "Audio/Sfx/Coin.mp3", 6));
    EXPECT_TRUE(hasFixed(scan, "Audio/Sfx/ShootCannon.ogg", 7));
    EXPECT_TRUE(hasFixed(scan, "Audio/Sfx/Shoot.ogg", 7));
    EXPECT_TRUE(hasFixed(scan, "Data/levels.json", 11));
    EXPECT_TRUE(hasFixed(scan, "level3.json", 12));
    EXPECT_TRUE(hasFixed(scan, "Data//7.json", 13));
    EXPECT_TRUE(hasFixed(scan, "Models/Hats/", 2));
    EXPECT_EQ(globs(scan.patterns), (Lined{{"Models/Hats/*.glb", 8}, {"Models/Hats/*", 9}, {"/ui/icon_*.png", 10}}));
    EXPECT_TRUE(scan.unresolved.empty());
}

TEST(LuaPathPatterns, ValuesAssignedAgainAreNotConstants) {
    const LuaPathScan scan = scanLuaPaths(
        "local DIR = \"A/\"\n"
        "DIR = \"B/\"\n"
        "ROOT = \"C/\"\n"
        "ROOT = \"D/\"\n"
        "local P = { hats = \"E/\" }\n"
        "P.hats = \"F/\"\n"
        "local Q = { hats = \"G/\" }\n"
        "Q[key] = \"H/\"\n"
        "function f(dir) return dir .. \"x.png\" end\n"
        "for _, d in ipairs({ \"I/\" }) do load(d .. \"y.png\") end\n"
        "load(DIR .. a .. \".png\")\n"
        "load(ROOT .. \"z.png\")\n"
        "load(P.hats .. b .. \".png\")\n"
        "load(Q.hats .. c .. \".png\")\n");
    ASSERT_TRUE(scan.parsed);
    EXPECT_EQ(globs(scan.patterns), (Lined{{"*x.png", 9}, {"*y.png", 10}, {"*z.png", 12}}));
    EXPECT_EQ(globs(scan.unresolved), (Lined{{"*.png", 11}, {"*.png", 13}, {"*.png", 14}}));
}

TEST(LuaPathPatterns, RequireOfAComputedNameIsAModulePattern) {
    const LuaPathScan scan = scanLuaPaths(
        "local PREFIX = \"games.a.\"\n"
        "local game = require(\"games.\" .. id)\n"
        "local data = require(PREFIX .. \"Data\")\n"
        "local any = require(name)\n"
        "local fixed = require(\"shared.Economy\")\n");
    ASSERT_TRUE(scan.parsed);
    EXPECT_EQ(globs(scan.patterns), (Lined{{"games/*.lua", 2}, {"games/a/Data.lua", 3}}));
    EXPECT_EQ(globs(scan.unresolved), (Lined{{"*.lua", 4}}));
    EXPECT_TRUE(scan.patterns[0].module && scan.patterns[1].module && scan.unresolved[0].module);
    // a literal require is a literal like any other (the API scan lists the module)
    EXPECT_TRUE(hasFixed(scan, "shared.Economy", 5));
}

TEST(LuaPathPatterns, TextThatIsNoPathNamesNothing) {
    const LuaPathScan scan = scanLuaPaths(
        "label(\"Score: \" .. n)\n"
        "label(string.format(\"%d / %d\", a, b))\n"
        "label(\"%d/%d\"):format(a, b)\n"
        "style.width = i .. \"px\"\n"
        "label(\"Hello \" .. name .. \"!\")\n"
        "label(\"Press A/B to \" .. action)\n"
        "Log.print(string.format(\"[Fnf] song end %s: health %d\", song, hp))\n"
        "label(\"x\" .. y .. \"\\n\")\n"
        "label(\"http://example.com/\" .. page)\n"
        "label(n .. \"/\" .. m)\n"
        "local string = { format = function(f) return f end }\n"
        "load(string.format(\"Shadowed/%s.png\", x))\n");
    ASSERT_TRUE(scan.parsed);
    EXPECT_TRUE(scan.patterns.empty()) << scan.patterns[0].glob << ":" << scan.patterns[0].line;
    EXPECT_TRUE(scan.unresolved.empty()) << scan.unresolved[0].glob << ":" << scan.unresolved[0].line;
}

TEST(LuaPathPatterns, APathThatMatchesEverythingIsUnresolvedOncePerPlace) {
    const LuaPathScan scan = scanLuaPaths(
        "load(name .. \".png\") load(name .. \".png\")\n"
        "load(name .. \".png\")\n"
        "load(string.format(\"%s/%s.glb\", folder, file))\n"
        "load(\"asset://\" .. path)\n"
        "load(name .. \"_icon.png\")\n");
    ASSERT_TRUE(scan.parsed);
    EXPECT_EQ(globs(scan.unresolved), (Lined{{"*.png", 1}, {"*.png", 2}, {"*/*.glb", 3}, {"asset://*", 4}}));
    // a fixed part of the file name is enough to resolve it
    EXPECT_EQ(globs(scan.patterns), (Lined{{"*_icon.png", 5}}));
}

TEST(LuaPathPatterns, KeepsEveryLiteralWithItsLine) {
    const LuaPathScan scan = scanLuaPaths(
        "local UIKit = require(\"shared.ui.UIKit\")\n"
        "local function thumb(x, y) return UIKit.sprite(\"/Textures/GameThumbnails.png\", 2048, 2048, x, y, 256, 256) end\n"
        "local TILES = {\n"
        "    { name = \"EVENT HORIZON\", thumb = \"/Textures/E/icon.png\" },\n"
        "    { name = 'long', file = [[data/long.json]] },\n"
        "}\n"
        "-- \"commented/out.png\"\n"
        "local escaped = \"a\\\\b.png\"\n");
    ASSERT_TRUE(scan.parsed);
    EXPECT_TRUE(hasFixed(scan, "/Textures/GameThumbnails.png", 2));
    EXPECT_TRUE(hasFixed(scan, "/Textures/E/icon.png", 4));
    EXPECT_TRUE(hasFixed(scan, "data/long.json", 5));
    EXPECT_TRUE(hasFixed(scan, "a\\b.png", 8));
    EXPECT_FALSE(std::any_of(scan.fixed.begin(), scan.fixed.end(), [](const LuaPathLiteral& literal) { return literal.text == "commented/out.png"; }));
}

TEST(LuaPathPatterns, ASourceThatDoesNotParseNamesNothing) {
    const LuaPathScan scan = scanLuaPaths("load(\"Models/\" .. name .. \".glb\"\nlocal x = 'kept?'\n");
    EXPECT_FALSE(scan.parsed);
    EXPECT_TRUE(scan.fixed.empty() && scan.patterns.empty() && scan.unresolved.empty());
    ASSERT_EQ(scan.diagnostics.size(), 1u);
    EXPECT_EQ(scan.diagnostics[0].line, 2u);
}

}
