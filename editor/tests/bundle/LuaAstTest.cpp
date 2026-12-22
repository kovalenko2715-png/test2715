// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// The Lua 5.4 parser under the bundle analyses (docs/specs/content-bundles.md R5, R20, D9): every
// string and comment form, the grammar, name resolution with shadowing, and that no input
// crashes it, hangs it or recurses without bound. The cost on a few hundred KB of Lua is reported
// as a benchmark (LuaScanBench).

#include "bundle/LuaAst.h"
#include "bundle/LuaApiScan.h"
#include "bundle/LuaPathPatterns.h"
#include "support/EditorTestSupport.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <string>
#include <vector>

namespace LuaAstTest_cpp {

using namespace jasperengine::editor;

std::vector<std::string> strings(const LuaAstTree& tree) {
    std::vector<std::string> found;
    for (const LuaAstExpr& e : tree.exprs) {
        if (e.kind == LuaAstExprKind::String) found.push_back(e.text);
    }
    return found;
}

// the Name expressions called `name`, in source order, with the local each resolves to
std::vector<int32_t> resolutions(const LuaAstTree& tree, const std::string& name) {
    std::vector<std::pair<uint32_t, int32_t>> found;
    for (const LuaAstExpr& e : tree.exprs) {
        if (e.kind == LuaAstExprKind::Name && e.text == name) found.push_back({e.line, e.var});
    }
    std::stable_sort(found.begin(), found.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
    std::vector<int32_t> vars;
    for (const auto& item : found) vars.push_back(item.second);
    return vars;
}

TEST(LuaAst, ReadsEveryStringFormWithEscapesDecoded) {
    const LuaAstTree tree = parseLuaAst(
        "local a = \"tab\\tq\\\"\"\n"
        "local b = 'it\\'s'\n"
        "local c = [[long\nline]]\n"
        "local d = [==[with ]] inside]==]\n"
        "local e = [[\nfirst newline dropped]]\n"
        "local f = \"\\x41\\65\\u{48}\\z\n      tail\"\n"
        "local g = \"a\\\nb\"\n"
        "local h = \"\\u{20AC}\"\n");
    ASSERT_TRUE(tree.parsed) << tree.diagnostics[0].message;
    EXPECT_EQ(strings(tree), (std::vector<std::string>{"tab\tq\"", "it's", "long\nline", "with ]] inside", "first newline dropped",
                                                       "AAHtail", "a\nb", "\xE2\x82\xAC"}));
    // lines run on through long strings, escaped line breaks and \z
    EXPECT_EQ(tree.vars.back().line, 12u);
}

TEST(LuaAst, SkipsCommentsAndKeepsWholeLineAnnotations) {
    const LuaAstTree tree = parseLuaAst(
        "---@compat 3\n"
        "-- \"not a string\"\n"
        "--[[ \"nor this\"\n ]]\n"
        "--[==[ ]] still a comment ]==]\n"
        "--[= a short comment, not a long bracket\n"
        "local x = 'kept' ---@single_copy (after code: not an annotation)\n"
        "  ---@single_copy\n");
    ASSERT_TRUE(tree.parsed) << tree.diagnostics[0].message;
    EXPECT_EQ(strings(tree), std::vector<std::string>{"kept"});
    ASSERT_EQ(tree.annotations.size(), 2u);
    EXPECT_EQ(tree.annotations[0].text, "compat 3");
    EXPECT_EQ(tree.annotations[0].line, 1u);
    EXPECT_EQ(tree.annotations[1].text, "single_copy");
    EXPECT_EQ(tree.annotations[1].line, 8u);
}

TEST(LuaAst, ParsesTheWholeGrammar) {
    const LuaAstTree tree = parseLuaAst(
        "local M <const> = {}\n"
        "local t <close> = nil\n"
        "function M.f(a, b, ...) return a // b, ... end\n"
        "function M.sub.g() end\n"
        "function M:method(x) self.x = x end\n"
        "local function rec(n) if n > 0 then return rec(n - 1) end end\n"
        "for i = 1, 10, 2 do M[i] = i ^ 2 ^ 2 end\n"
        "for k, v in pairs(M) do print(k, v) end\n"
        "while false do break end\n"
        "repeat local done = true until done\n"
        "do goto skip end\n"
        "::skip::\n"
        "if a then elseif b then else end\n"
        "local s = #M .. 'x' .. - -1 .. ~5 .. (1 << 2 | 3 & 4 ~ 5 >> 1)\n"
        "local call = f{1, 2; three = 3, ['four'] = 4} or f'str' or f\"s\":m()\n"
        "local n = 0x1p4 + 1e-3 + .5 + 3. + 0xA.8\n"
        "return M\n");
    ASSERT_TRUE(tree.parsed) << tree.diagnostics[0].message;
    EXPECT_GT(tree.stats.size(), 15u);
    // `..` is right-associative and binds looser than arithmetic
    const LuaAstTree concat = parseLuaAst("local s = 'a' .. 1 + 2 .. 'b'\n");
    ASSERT_TRUE(concat.parsed);
    const int32_t root = concat.vars[0].init;
    ASSERT_EQ(concat.exprs[static_cast<size_t>(root)].kind, LuaAstExprKind::Binary);
    EXPECT_EQ(concat.exprs[static_cast<size_t>(root)].text, "..");
    EXPECT_EQ(concat.exprs[static_cast<size_t>(concat.exprs[static_cast<size_t>(root)].a)].kind, LuaAstExprKind::String);
    const LuaAstExpr& right = concat.exprs[static_cast<size_t>(concat.exprs[static_cast<size_t>(root)].b)];
    EXPECT_EQ(right.text, "..");
    EXPECT_EQ(concat.exprs[static_cast<size_t>(right.a)].text, "+");
}

TEST(LuaAst, ResolvesNamesAsLuaScopesThem) {
    const LuaAstTree tree = parseLuaAst(
        "local M = require('m')\n"          // var 0
        "print(M)\n"                         // M -> 0
        "do\n"
        "  local M = {}\n"                   // var 1
        "  print(M)\n"                       // M -> 1
        "end\n"
        "print(M)\n"                         // M -> 0
        "local function f(M) return M end\n" // f, then its parameter M
        "local M = M\n"                      // the new M reads the old one
        "print(M)\n"
        "repeat local r = 1 until r\n"       // the condition sees the body's local
        "for i = 1, 2 do end print(i)\n");   // the loop variable ends with the loop
    ASSERT_TRUE(tree.parsed) << tree.diagnostics[0].message;
    const std::vector<int32_t> m = resolutions(tree, "M");
    ASSERT_EQ(m.size(), 6u);
    EXPECT_EQ(m[0], 0);
    EXPECT_EQ(m[1], 1);
    EXPECT_EQ(m[2], 0);
    EXPECT_EQ(tree.vars[static_cast<size_t>(m[3])].origin, LuaAstVarOrigin::Parameter);
    EXPECT_EQ(m[4], 0);         // `local M = M`'s value
    EXPECT_NE(m[5], 0);         // the later print: the new M
    EXPECT_GE(tree.vars[static_cast<size_t>(m[5])].init, 0);
    EXPECT_GE(resolutions(tree, "r")[0], 0);
    EXPECT_EQ(resolutions(tree, "i").back(), -1);
    EXPECT_EQ(resolutions(tree, "print")[0], -1);

    // assignments after the declaration are counted, and a global's first value kept
    const LuaAstTree writes = parseLuaAst("local a = 1\na = 2\nG = 'x'\nG = 'y'\nH = 'h'\nfunction F() end\n");
    ASSERT_TRUE(writes.parsed);
    EXPECT_EQ(writes.vars[0].writes, 1u);
    EXPECT_EQ(writes.globals.at("G").writes, 2u);
    EXPECT_EQ(writes.exprs[static_cast<size_t>(writes.globals.at("H").value)].text, "h");
    EXPECT_EQ(writes.globals.at("F").writes, 1u);
}

TEST(LuaAst, MalformedSourcesGiveADiagnosticAndNothingElse) {
    const char* const broken[] = {
        "local x = \n",
        "local s = 'unfinished\n",
        "local s = [[unfinished\n",
        "--[[ unfinished comment\n",
        "x = 1 2\n",
        "function f() \n",
        "if a then\n",
        "local x = '\\q'\n",
        "local x = 3..4\n",
        "return 1\nlocal after = 2\n",
        "local x = [=x]\n",
        "f() = 1\n",
        "local t = {1, 2\n",
        "print(...) local function g() return ... end\n",
        "local x <bad> = 1\n",
        "\x80\n",
        ")",
        "",
    };
    for (const char* source : broken) {
        const LuaAstTree tree = parseLuaAst(source);
        if (std::string(source).empty()) {
            EXPECT_TRUE(tree.parsed);
            continue;
        }
        EXPECT_FALSE(tree.parsed) << source;
        ASSERT_EQ(tree.diagnostics.size(), 1u) << source;
        EXPECT_FALSE(tree.diagnostics[0].message.empty()) << source;
        EXPECT_TRUE(tree.exprs.empty() && tree.stats.empty() && tree.vars.empty()) << source;
    }
    const LuaAstTree unclosed = parseLuaAst("local function f()\n  local x = 1\n\n");
    ASSERT_EQ(unclosed.diagnostics.size(), 1u);
    EXPECT_EQ(unclosed.diagnostics[0].message, "'end' expected (to close 'function' at line 1) near <eof>");
    EXPECT_EQ(unclosed.diagnostics[0].line, 4u);
}

TEST(LuaAst, NestingPastLuasLimitFailsInsteadOfRecursing) {
    // parentheses, tables, functions and blocks nested far past LUAI_MAXCCALLS
    const int deep = 100000;
    const std::vector<std::string> sources = {
        "local x = " + std::string(deep, '(') + "1" + std::string(deep, ')') + "\n",
        "local t = " + std::string(deep, '{') + std::string(deep, '}') + "\n",
        [&] {
            std::string s;
            for (int i = 0; i < deep; i++) s += "do ";
            for (int i = 0; i < deep; i++) s += "end ";
            return s;
        }(),
        [&] {
            std::string s = "local x = 1";
            for (int i = 0; i < deep; i++) s += " .. 'a'";
            return s;
        }(),
        [&] {
            std::string s = "local x = ";
            for (int i = 0; i < deep; i++) s += "- ";
            return s + "1\n";
        }(),
    };
    for (const std::string& source : sources) {
        const LuaAstTree tree = parseLuaAst(source);
        EXPECT_FALSE(tree.parsed);
        ASSERT_EQ(tree.diagnostics.size(), 1u);
        EXPECT_EQ(tree.diagnostics[0].message, "too deeply nested");
    }
    // what Lua itself accepts still parses
    const LuaAstTree fine = parseLuaAst("local x = " + std::string(150, '(') + "1" + std::string(150, ')') + "\n");
    EXPECT_TRUE(fine.parsed) << (fine.diagnostics.empty() ? "" : fine.diagnostics[0].message);
}

TEST(LuaAst, EveryPrefixOfASourceParsesOrFailsCleanly) {
    // a file cut anywhere (a half-saved script): never a crash, an empty tree when it fails
    const std::string source =
        "---@compat 1\nlocal UIKit = require(\"shared.ui.UIKit\")\nlocal M = { a = 1, ['b'] = [[x]] }\n"
        "function M:f(x, ...) local s = string.format('%s/%d.png', x, 2) return UIKit.sprite('/T/' .. s, ...) end\n"
        "--[==[ c ]==] return M\n";
    for (size_t cut = 0; cut <= source.size(); cut++) {
        const LuaAstTree tree = parseLuaAst(source.substr(0, cut));
        EXPECT_TRUE(tree.parsed || tree.diagnostics.size() == 1u) << cut;
        const LuaApiScan api = scanLuaApi(tree);
        const LuaPathScan paths = scanLuaPaths(tree);
        if (!tree.parsed) {
            EXPECT_TRUE(api.uses.empty() && api.exportsOpen && paths.fixed.empty() && paths.patterns.empty()) << cut;
        }
    }
}

// a module in the shapes of a real game's scripts, repeated to a few hundred KB
std::string syntheticModule(int index) {
    const std::string n = std::to_string(index);
    return "-- module " + n + ": a comment with \"quotes\" and [[brackets]]\n"
           "---@compat 2\n"
           "local Economy = require(\"shared.Economy\")\n"
           "local UIKit = require('shared.ui.UIKit')\n"
           "local SFX = \"Audio/Sfx/\"\n"
           "local M" + n + " = { name = 'm" + n + "', values = { 1, 2, 3, [4] = 'four' } }\n"
           "function M" + n + ".start(self, dt)\n"
           "    local coins = Economy.getMoney() + dt * 2\n"
           "    Economy.addMoney(coins // 3)\n"
           "    self.icon = UIKit.sprite(\"/Textures/GameThumbnails.png\", 2048, 2048, 0, 0, 256, 256)\n"
           "    Audio.playOneShot(SFX .. \"Coin.mp3\", 0.4, 1)\n"
           "    for i, v in ipairs(self.items or {}) do\n"
           "        if v.kind == 'hat' then self:load(\"Models/Hats/\" .. v.id .. \".glb\") elseif v.kind then print(v) end\n"
           "    end\n"
           "    return string.format(\"Audio/Music/%s.ogg\", self.track)\n"
           "end\n"
           "function M" + n + ":load(path) self.path = path end\n"
           "return M" + n + "\n";
}

TEST(LuaScanBench, ScansAFewHundredKilobytesLinearly) {
    std::string source;
    int modules = 0;
    while (source.size() < 400 * 1024) source += syntheticModule(modules++);
    // one chunk of many modules: the last return is the file's; the rest are cut into blocks
    std::string chunk;
    for (int i = 0; i < modules; i++) {
        std::string module = syntheticModule(i);
        module.replace(module.rfind("return"), std::string::npos, "");
        chunk += "do\n" + module + "end\n";
    }
    chunk += "return {}\n";

    const auto start = std::chrono::steady_clock::now();
    const LuaAstTree tree = parseLuaAst(chunk);
    const LuaApiScan api = scanLuaApi(tree);
    const LuaPathScan paths = scanLuaPaths(tree);
    const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
    ASSERT_TRUE(tree.parsed) << tree.diagnostics[0].message;
    ASSERT_EQ(api.uses.size(), 2u);
    EXPECT_EQ(api.uses[0].names, (std::vector<std::string>{"addMoney", "getMoney"}));
    EXPECT_GE(paths.patterns.size(), static_cast<size_t>(modules));

    // the same source twice as long costs about twice as much: no part is quadratic
    const std::string twice = chunk.substr(0, chunk.size() - 10) + chunk;
    const auto startTwice = std::chrono::steady_clock::now();
    const LuaAstTree treeTwice = parseLuaAst(twice);
    scanLuaApi(treeTwice);
    scanLuaPaths(treeTwice);
    const double msTwice = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - startTwice).count();

    const double kb = static_cast<double>(chunk.size()) / 1024.0;
    std::printf("[bench] Lua bundle scans: %.0f KB in %.1f ms (%.1f MB/s), %.0f KB in %.1f ms (budget 100 ms per 400 KB)\n", kb, ms,
                kb / 1024.0 / (ms / 1000.0), kb * 2, msTwice);
    const double slack = jasperengine::editor::test::perfSlack();
    if (slack > 0.0) {
        EXPECT_LT(ms, 100.0 * slack * kb / 400.0);
        EXPECT_LT(msTwice, 3.0 * ms * slack);
    }
}

}
