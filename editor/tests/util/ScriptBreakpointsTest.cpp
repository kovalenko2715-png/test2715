// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

// The user's Lua breakpoints (editor/util/ScriptBreakpoints.h, docs/specs/script-debugging.md AC16,
// R26, R27, R41): set on a line with code or refused naming the nearest one, chunk names under the
// Lua root, toggle, the engine's list, and the workspace file's round trip (per user, omitted when
// there are none).

#include "Workspace.h"
#include "script/LuaBreakpoints.h"
#include "util/ScriptBreakpoints.h"

#include "TempDir.h"

#include <gtest/gtest.h>
#include <yaml-cpp/yaml.h>

#include <cstdio>
#include <fstream>
#include <string>

namespace ScriptBreakpointsTest_cpp {

using namespace jasperengine;
using namespace jasperengine::editor;

namespace {

    const char* const PLAYER =
        "local Player = {}\n"            // 1
        "\n"                             // 2
        "function Player:update(dt)\n"   // 3
        "    -- move\n"                  // 4
        "    self.x = self.x + dt\n"     // 5
        "end\n"                          // 6
        "\n"                             // 7
        "return Player\n";               // 8

    struct Fixture {
        jasperengine::test::TempDir dir;
        ScriptBreakpoints::Roots roots;
        Fixture() {
            dir.write("scripts/Player.lua", PLAYER);
            dir.write("lua/util.lua", "return {}\n");
            roots.project = dir.path();
            roots.lua = dir.path();
        }
    };

}

TEST(ScriptBreakpoints, ALineWithCodeIsSetAndOneWithoutNamesTheNearest) {
    Fixture f;
    ScriptBreakpoints breakpoints;
    std::string error;
    ScriptBreakpoint wanted;
    wanted.file = "scripts/Player.lua";
    wanted.line = 4;
    EXPECT_FALSE(breakpoints.set(f.roots, wanted, error));
    EXPECT_EQ(error, "line 4 of scripts/Player.lua has no code; the nearest line with code is 5");
    EXPECT_TRUE(breakpoints.list().empty());

    wanted.line = 5;
    wanted.condition = "dt > 1";
    ScriptBreakpoint stored;
    ASSERT_TRUE(breakpoints.set(f.roots, wanted, error, &stored)) << error;
    EXPECT_EQ(stored.id, 1u);
    EXPECT_TRUE(breakpoints.verified(f.roots, stored));
    ASSERT_EQ(LuaBreakpoints::list().size(), 1u);
    EXPECT_EQ(LuaBreakpoints::list()[0].line, 5);
    EXPECT_EQ(LuaBreakpoints::list()[0].sources, (std::vector<std::string>{"@scripts/Player.lua"}));

    // the same file and line again updates it
    wanted.condition.clear();
    wanted.logMessage = "dt {dt}";
    ASSERT_TRUE(breakpoints.set(f.roots, wanted, error, &stored)) << error;
    ASSERT_EQ(breakpoints.list().size(), 1u);
    EXPECT_EQ(breakpoints.list()[0].logMessage, "dt {dt}");
    EXPECT_EQ(stored.id, 1u);

    // refusals name the fix
    wanted.file = "scripts/Missing.lua";
    EXPECT_FALSE(breakpoints.set(f.roots, wanted, error));
    EXPECT_NE(error.find("cannot read scripts/Missing.lua"), std::string::npos) << error;
    wanted.file = "../outside.lua";
    EXPECT_FALSE(breakpoints.set(f.roots, wanted, error));
    EXPECT_NE(error.find("is not in the project"), std::string::npos) << error;
    f.dir.write("scripts/notes.txt", "x\n");
    wanted.file = "scripts/notes.txt";
    wanted.line = 1;
    EXPECT_FALSE(breakpoints.set(f.roots, wanted, error));
    EXPECT_NE(error.find("not a Lua script"), std::string::npos) << error;
    wanted.file = "scripts/Player.lua";
    wanted.line = 5;
    wanted.condition = "dt >";
    EXPECT_FALSE(breakpoints.set(f.roots, wanted, error));
    EXPECT_NE(error.find("condition: not a Lua expression"), std::string::npos) << error;

    breakpoints.clear();
    breakpoints.apply(f.roots);
    EXPECT_TRUE(LuaBreakpoints::list().empty());
}

TEST(ScriptBreakpoints, ChunkNamesFollowTheLuaRoot) {
    Fixture f;
    EXPECT_EQ(ScriptBreakpoints::chunkNames(f.roots, "scripts/Player.lua"), (std::vector<std::string>{"@scripts/Player.lua"}));
    ScriptBreakpoints::Roots underLua = f.roots;
    underLua.lua = f.dir.path() / "scripts";
    EXPECT_EQ(ScriptBreakpoints::chunkNames(underLua, "scripts/Player.lua"),
              (std::vector<std::string>{"@Player.lua", "@scripts/Player.lua"}));
    EXPECT_EQ(ScriptBreakpoints::normalizeFile(f.roots, (f.dir.path() / "scripts" / "Player.lua").string()), "scripts/Player.lua");
    EXPECT_EQ(ScriptBreakpoints::normalizeFile(f.roots, "./scripts/../scripts/Player.lua"), "scripts/Player.lua");
}

TEST(ScriptBreakpoints, ToggleAddsThenRemoves) {
    Fixture f;
    ScriptBreakpoints breakpoints;
    std::string error;
    ASSERT_TRUE(breakpoints.toggle(f.roots, "scripts/Player.lua", 3, error)) << error;
    EXPECT_NE(breakpoints.find("scripts/Player.lua", 3), nullptr);
    ASSERT_TRUE(breakpoints.toggle(f.roots, "scripts/Player.lua", 3, error)) << error;
    EXPECT_EQ(breakpoints.find("scripts/Player.lua", 3), nullptr);
    EXPECT_FALSE(breakpoints.toggle(f.roots, "scripts/Player.lua", 7, error));
    EXPECT_NE(error.find("nearest line with code is"), std::string::npos) << error;
    breakpoints.apply(f.roots);
}

TEST(ScriptBreakpoints, AFileThatChangedLeavesItUnverified) {
    Fixture f;
    ScriptBreakpoints breakpoints;
    std::string error;
    ScriptBreakpoint wanted;
    wanted.file = "scripts/Player.lua";
    wanted.line = 5;
    ScriptBreakpoint stored;
    ASSERT_TRUE(breakpoints.set(f.roots, wanted, error, &stored)) << error;
    f.dir.write("scripts/Player.lua", "return {}\n");
    EXPECT_FALSE(breakpoints.verified(f.roots, stored));
    breakpoints.clear();
    breakpoints.apply(f.roots);
}

// review finding 10: lines inserted above move the breakpoint with its statement; a line that is gone
// leaves it unverified where it was
TEST(ScriptBreakpoints, BreakpointsFollowTheirLineWhenTheFileChanges) {
    Fixture f;
    ScriptBreakpoints breakpoints;
    std::string error;
    ScriptBreakpoint wanted;
    wanted.file = "scripts/Player.lua";
    wanted.line = 5;
    ScriptBreakpoint stored;
    ASSERT_TRUE(breakpoints.set(f.roots, wanted, error, &stored)) << error;
    EXPECT_EQ(stored.lineText, "self.x = self.x + dt");

    const std::string edited = std::string("-- added\n-- added\n") + PLAYER;
    EXPECT_EQ(ScriptBreakpoints::followLine(edited, 5, stored.lineText), 7);
    EXPECT_EQ(ScriptBreakpoints::followLine(PLAYER, 5, stored.lineText), 5);
    EXPECT_EQ(ScriptBreakpoints::followLine("return {}\n", 5, stored.lineText), 0);
    EXPECT_EQ(ScriptBreakpoints::followLine("return {}\n", 5, ""), 5) << "an old workspace's entry has no text";

    const size_t before = breakpoints.revision();
    EXPECT_TRUE(breakpoints.follow("scripts/Player.lua", edited));
    EXPECT_NE(breakpoints.revision(), before);
    EXPECT_EQ(breakpoints.find("scripts/Player.lua", 5), nullptr);
    ASSERT_NE(breakpoints.find("scripts/Player.lua", 7), nullptr);

    // saved: Play start follows the file on disk (followFiles) and the engine gets the new line
    f.dir.write("scripts/Player.lua", edited);
    breakpoints.apply(f.roots);
    ASSERT_EQ(LuaBreakpoints::list().size(), 1u);
    EXPECT_EQ(LuaBreakpoints::list()[0].line, 7);
    EXPECT_TRUE(breakpoints.verified(f.roots, *breakpoints.find("scripts/Player.lua", 7)));

    // the statement replaced by another on the same line: it stays, unverified
    f.dir.write("scripts/Player.lua", std::string("-- added\n-- added\n") +
                                          "local Player = {}\n\nfunction Player:update(dt)\n    -- move\n    self.y = 0\nend\n\nreturn Player\n");
    EXPECT_FALSE(breakpoints.followFiles(f.roots));
    ASSERT_NE(breakpoints.find("scripts/Player.lua", 7), nullptr);
    EXPECT_FALSE(breakpoints.verified(f.roots, *breakpoints.find("scripts/Player.lua", 7)));

    // the workspace keeps the text, so this survives a restart
    const std::vector<ScriptBreakpoint> read = ScriptBreakpoints::decode(YAML::Load(YAML::Dump(ScriptBreakpoints::encode(breakpoints.list()))));
    ASSERT_EQ(read.size(), 1u);
    EXPECT_EQ(read[0].lineText, "self.x = self.x + dt");
    breakpoints.clear();
    breakpoints.apply(f.roots);
}

// R37: the gutter popup's draft shows a breakpoint's settings and Apply sets what it edits; a refusal
// keeps the list as it was and its message names the fix (the status row shows it)
TEST(ScriptBreakpoints, GutterPopupDraftAppliesItsSettings) {
    Fixture f;
    ScriptBreakpoints breakpoints;
    std::string error;
    ASSERT_TRUE(breakpoints.toggle(f.roots, "scripts/Player.lua", 5, error)) << error;
    ScriptBreakpointDraft draft = ScriptBreakpointDraft::of(*breakpoints.find("scripts/Player.lua", 5));
    EXPECT_TRUE(draft.enabled);
    EXPECT_STREQ(draft.condition, "");
    std::snprintf(draft.condition, sizeof(draft.condition), "%s", "dt > 0.5");
    std::snprintf(draft.logMessage, sizeof(draft.logMessage), "%s", "x={self.x}");
    draft.hitCount = -3;
    draft.enabled = false;
    ASSERT_TRUE(breakpoints.set(f.roots, draft.toBreakpoint("scripts/Player.lua", 5), error)) << error;
    const ScriptBreakpoint* stored = breakpoints.find("scripts/Player.lua", 5);
    ASSERT_NE(stored, nullptr);
    EXPECT_EQ(stored->condition, "dt > 0.5");
    EXPECT_EQ(stored->logMessage, "x={self.x}");
    EXPECT_EQ(stored->hitCount, 0) << "a negative hit count is every hit";
    EXPECT_FALSE(stored->enabled);
    ASSERT_EQ(LuaBreakpoints::list().size(), 1u);
    EXPECT_FALSE(LuaBreakpoints::list()[0].enabled);

    // reopened, the popup shows what was applied
    const ScriptBreakpointDraft reopened = ScriptBreakpointDraft::of(*stored);
    EXPECT_STREQ(reopened.condition, "dt > 0.5");
    EXPECT_STREQ(reopened.logMessage, "x={self.x}");
    EXPECT_FALSE(reopened.enabled);

    std::snprintf(draft.condition, sizeof(draft.condition), "%s", "dt >");
    EXPECT_FALSE(breakpoints.set(f.roots, draft.toBreakpoint("scripts/Player.lua", 5), error));
    EXPECT_NE(error.find("condition: not a Lua expression"), std::string::npos) << error;
    EXPECT_EQ(breakpoints.find("scripts/Player.lua", 5)->condition, "dt > 0.5");
    breakpoints.clear();
    breakpoints.apply(f.roots);
}

// R27: per user, in .jasperengine/user/workspace.yaml, read back; none writes no key
TEST(ScriptBreakpoints, WorkspaceRoundTrip) {
    std::vector<ScriptBreakpoint> list(2);
    list[0].file = "scripts/Player.lua";
    list[0].line = 5;
    list[0].condition = "self.x > 2";
    list[0].hitCount = 3;
    list[1].file = "scripts/Player.lua";
    list[1].line = 8;
    list[1].logMessage = "x {self.x}";
    list[1].enabled = false;
    const YAML::Node node = ScriptBreakpoints::encode(list);
    EXPECT_FALSE(node[0]["enabled"]) << "enabled is the default";
    EXPECT_FALSE(node[0]["logMessage"]);
    const std::vector<ScriptBreakpoint> read = ScriptBreakpoints::decode(YAML::Load(YAML::Dump(node)));
    ASSERT_EQ(read.size(), 2u);
    EXPECT_EQ(read[0].condition, "self.x > 2");
    EXPECT_EQ(read[0].hitCount, 3);
    EXPECT_TRUE(read[0].enabled);
    EXPECT_EQ(read[1].logMessage, "x {self.x}");
    EXPECT_FALSE(read[1].enabled);

    jasperengine::test::TempDir dir;
    std::filesystem::create_directories(Workspace::getUserDirectory(dir.path()));
    {
        std::ofstream file(Workspace::getUserDirectory(dir.path()) / "workspace.yaml");
        file << "selectedScene: 1\nbreakpoints:\n" << YAML::Dump(node) << "\n";
    }
    Workspace workspace;
    workspace.load(dir.path());
    ASSERT_EQ(workspace.getBreakpoints().size(), 2u);
    EXPECT_EQ(workspace.getBreakpoints()[1].line, 8);
    {
        std::ofstream file(Workspace::getUserDirectory(dir.path()) / "workspace.yaml");
        file << "selectedScene: 1\n";
    }
    workspace.load(dir.path());
    EXPECT_TRUE(workspace.getBreakpoints().empty());
}

}  // namespace ScriptBreakpointsTest_cpp
